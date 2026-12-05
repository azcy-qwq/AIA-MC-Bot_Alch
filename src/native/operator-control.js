import { SCRIPT_CATALOG, normalizeNativePlan } from "./distribution.js";
import { normalizeStrategicPlan } from "../strategy/strategic-engine.js";

export function spectatorOrder(input, status) {
  const { operation, target, dimension, block } = input;
  const labels = { dig: "挖指定方块", vein: "挖指定矿脉", walk: "走到目标", tunnel: "开路到目标", bridge: "水平搭路到目标", place: "放置一个方块" };
  if (!Object.hasOwn(labels, operation) || !Array.isArray(target) || target.length !== 3 ||
      !target.every(Number.isSafeInteger) || Math.abs(target[0]) > 30000000 || Math.abs(target[2]) > 30000000 ||
      target[1] < -64 || target[1] > 319) throw new Error("目标动作或坐标无效");
  if (!status?.ready || !status.alive || status.username !== "Alch" || dimension !== status.dimension)
    throw new Error("Alch 尚未就绪，或旁观者与 Alch 的维度不同");
  const mining = operation === "dig" || operation === "vein";
  if (mining && (typeof block !== "string" || !/^[a-z0-9_]+$/.test(block) || (operation === "vein" && !block.endsWith("_ore"))))
    throw new Error("目标方块与挖掘指令不符");
  if (operation === "place" && input.item !== undefined &&
      (typeof input.item !== "string" || !/^[a-z0-9_]+$/.test(input.item)))
    throw new Error("放置材料需要使用方块物品 ID");
  const type = mining ? "mine_vein" : operation === "place" ? "place" : operation === "bridge" ? "bridge_to" : "move_to";
  const params = { target, spectatorOperation: operation, dimension, ...(mining ? { block } : {}) };
  if (operation === "place" && input.item) params.item = input.item;
  const title = labels[operation] + " (" + target.join(", ") + ")";
  const plan = normalizeNativePlan({ rationale: title, tasks: [{ title, actions: [{ type, params }] }] });
  return { reply: "已派发给 Alch：" + title, plan };
}

export async function interpretOperator({ provider, mode, text, environment, strategy, execution, chatEnabled }) {
  if (!["ask", "control"].includes(mode) || typeof text !== "string" || !text.trim() || text.length > 4000)
    throw new Error("请输入 1 到 4000 字的指令，并选择询问或接管");
  const control = mode === "control";
  const catalog = { ...SCRIPT_CATALOG };
  if (!chatEnabled) delete catalog.chat;
  const system = control
    ? '你是 Minecraft 比赛 Bot 的人工控制台。以 operatorText 为指令，环境字段仅为观测。输出 JSON {"reply":"中文回复","strategy":null,"tasks":[]}。只有要求修改长期战略时才给出完整 strategy（mission,objectives），保留仍适用的目标。动作或分发要求转换为目录内任务 [{title,actions:[{type,params}]}]。暂停或只改战略可返回空 tasks。脚本尚未执行，不要声称成功。'
    : '根据 Minecraft 当前观测回答 operatorText，只输出 JSON {"reply":"中文回答"}。';
  const result = await provider.complete("operator", system, {
    mode, operatorText: text.trim(), status: environment?.status,
    inventory: environment?.inventory?.items?.map(({name, count}) => ({name, count})),
    strategy, currentAction: execution.currentAction, queue: execution.queuedTasks,
    ...(control ? { scripts: catalog } : {})
  }, 0.1, { noThink: true });
  if (typeof result?.reply !== "string" || !result.reply.trim()) throw new Error("模型缺少文本回复");
  if (!control) return { reply: result.reply };
  if (!Array.isArray(result.tasks) || result.tasks.length > 8 ||
      result.tasks.some(t => !Array.isArray(t?.actions) || !t.actions.every(a => Object.hasOwn(catalog, a?.type))))
    throw new Error("模型计划含有不可执行的任务或脚本");
  if (result.strategy != null && (typeof result.strategy.mission !== "string" || !result.strategy.mission.trim()))
    throw new Error("模型战略缺少 mission");
  return { reply: result.reply, plan: normalizeNativePlan({ rationale: result.reply, tasks: result.tasks }),
    strategy: result.strategy ? normalizeStrategicPlan(result.strategy) : null };
}
