import { randomUUID } from "node:crypto";
import { buildDistributionContext, canContinueWithoutHealing, compactDistributionPlan } from "./distribution-context.js";
import { mkdir, readFile, rename, writeFile } from "node:fs/promises";
import path from "node:path";
import { selectEarlyGameWork } from "./early-game.js";
import { distributionSafetyHold, selectDistributionPreset } from "./distribution-presets.js";

function warningEnvironmentKey(snapshot = {}) {
  const status = snapshot.status || {};
  const position = Array.isArray(status.pos) ? status.pos.map(value => Math.floor(Number(value) || 0)) : null;
  const inventory = (snapshot.inventory?.items || []).map(item => [item.name, Number(item.count) || 0]).sort((a, b) => String(a[0]).localeCompare(String(b[0])));
  const hostiles = (snapshot.entities || []).filter(entity => entity.hostile || entity.is_hostile || ["hostile", "monster"].includes(entity.type)).map(entity => entity.name || entity.type).sort();
  return JSON.stringify([status.dimension || null, position, status.is_day, hostiles, inventory]);
}
function coordinateKey(value) {
  const coordinates = Array.isArray(value) ? value : typeof value === "string" ? value.trim().split(/[\s,]+/).map(Number) : null;
  return Array.isArray(coordinates) && coordinates.length === 3 && coordinates.every(Number.isFinite)
    ? coordinates.map(Math.floor).join(",") : null;
}

export const SCRIPT_CATALOG = {
  explore_cave: { caveId: "由入口命名并复用", maxNodes: 160, targets: [{ item: "diamond", count: 4 }, { item: "obsidian", count: 4 }], minXpLevel: 30 },
  gather_resources: { surveyId: "地表资源区", maxNodes: 160, targets: [{ item: "sugar_cane", count: 138 }, { item: "leather", count: 46 }], note: "targets填产物名；leather由C++搜索牛/马等动物，甘蔗先采近处并保根" },
  build_enchanting_area: { bookshelves: 15, optional: true, maxRuntimeMs: 180000 },
  enchant_equipment: { minLevel: 30, optional: true, maxRuntimeMs: 180000 },
  chop_tree: { targetCount: 32, radius: 24, exploreSteps: 6, finishTree: false, note: "在主世界地表启动。targetCount 是背包总数，到量收柱结束；明确需要整树时才设 finishTree:true" },
  collect_seeds: { radius: 10, maxGrass: 12, note: "有界挖掘附近短草/高草，获得小麦种子后停止" },
  mine_vein: { types: ["iron_ore", "deepslate_iron_ore"], targetCount: 16, note: "targetCount按掉落物背包总数计算；不要只为向上挖掘采集垫脚石" },
  collect_drops: { types: ["raw_iron"], radius: 6 },
  fishbone_mine: { laneId: "1", stopWhen: ["lane_complete", "danger", "no_tool", "inventory_full"] },
  staircase_up: { direction: "x", steps: 8, note: "指定最终高度时填 targetY，到达即停" }, staircase_down: { direction: "x", steps: 8, note: "指定最终高度时填 targetY，到达即停" },
  move_to: { target: [0, 64, 0], construct: false, note: "下界封闭通道使用 coveredTunnel:true，target 为落脚格，steps 为本段步数" }, route_navigate: { to: "家", construct: false },
  navigation_recover: { target: [0, 64, 0] },
  bridge_to: { target: [0, 64, 0], guarded: true, note: "水平搭路；终点为脚部坐标。有盾时潜行举盾，材料可省略以自动选垫块" },
  pillar: { height: 3, material: "cobblestone" }, place: { item: "torch", pos: [0, 64, 0], note: "临时工作台和熔炉使用 workshop 自动回收与回填" },
  interact: { pos: [0, 64, 0], item: "wooden_hoe", note: "水面钓鱼用 fishing_rod，装岩浆用 bucket 和 fillFrom:lava。喂食用 item 和 entity_id。" },
  workshop: { mode: "craft|smelt|store|take", items: [{ item: "stick", count: 8 }] },
  discard_items: { items: [{ item: "cobbled_deepslate", count: 64 }] },
  craft: { item: "crafting_table", count: 1 }, equip: { item: "iron_sword", slot: "hand" },
  open_chest: { target: [0, 64, 0], note: "指定箱子方块坐标，开箱即完成，不取放物品" },
  mark_anchor: { name: "矿洞入口" }, maintain: { home: "家" }, inspect_state: { note: "可选 nearbyChests、exposedDebris、workbenchSupplies、fishingSurvey、husbandry 或 positions 坐标列表" },
  chat: { message: "不超过100字符，不以斜线开头" }
};
const RETIRED_BUILD_SCRIPTS = new Set(["build_workarea", "build_base", "build_house"]);
const containsRetiredWork = task => Array.isArray(task?.actions)
  && task.actions.some(action => (RETIRED_BUILD_SCRIPTS.has(action?.type) || action?.params?.spectatorOperation));
const RESOURCE_SEARCHES = new Set(["mine_vein", "chop_tree", "gather_resources"]);

// A new count or search radius still targets the same nearby resources.
// Stop replaying exhausted searches until the bot moves or the cooldown ends.
function resourceSearchKey(action) {
  if (!RESOURCE_SEARCHES.has(action?.type)) return null;
  const params = action.params || {};
  const targets = action.type === "gather_resources"
    ? (Array.isArray(params.targets) ? params.targets.map(target => target?.item) : [])
    : params.types;
  return JSON.stringify([action.type, Array.isArray(targets) ? [...new Set(targets)].sort() : []]);
}

export function normalizeNativePlan(raw) {
  if (!raw || !Array.isArray(raw.tasks)) throw new Error("Distribution 必须返回 tasks 数组");
  const tasks = raw.tasks.filter(task => !containsRetiredWork(task)).slice(0, 8).map((task, i) => {
    if (!Array.isArray(task.actions) || task.actions.length < 1 || task.actions.length > 16) throw new Error("每个任务需含1到16个完整脚本");
    const actions = task.actions.map(action => {
      if (!Object.hasOwn(SCRIPT_CATALOG, action.type)) throw new Error(`仅允许 C++ 自动化脚本，拒绝 ${action.type}`);
      if (action.params != null && (typeof action.params !== "object" || Array.isArray(action.params))) throw new Error("脚本参数需为对象");
      return { type: action.type, params: action.params || {} };
    });
    return { id: `${task.id || `work-${i}`}-${randomUUID()}`, title: String(task.title || "自动化工作"), goal: String(task.goal || ""), failureRecovery: Boolean(task.failureRecovery), actions };
  });
  return { planId: `native-${randomUUID()}`, rationale: String(raw.rationale || ""), priorities: raw.priorities || [], tasks, createdAt: Date.now() };
}
export class NativeDistribution {
  constructor({ provider, eventBus, memory, memoryArchive, inventoryBrief = null, progressLedger = null, filePath = "data/distribution-state.json", isChatEnabled = () => false, earlyGame = false, programmaticOnly = false, goalSession = null }) {
    Object.assign(this, { provider, events: eventBus, memory, memoryArchive, inventoryBrief, progressLedger, filePath, isChatEnabled });
    this.currentPlan = null;
    this.running = null;
    this.lastRunAt = 0;
    this.lastFailure = null;
    this.continuingTask = null;
    this.continuationProgress = null;
    this.resumeExact = false;
    this.warningRetryAt = 0;
    this.warningFailureKey = null;
    this.warningFailureCount = 0;
    this.warningBlocked = null;
    this.lastNavigationRecovery = null;
    this.saving = Promise.resolve();
    // Emergency scripts borrow the executor, but never own the ordinary
    // work continuation. Keep the interrupted resource job across restarts.
    this.goalSession = goalSession;
    this.goalComplete = false;
    this.recentGoalSteps = [];
    this.goalWait = null;
    this.earlyGame = earlyGame;
    this.programmaticOnly = programmaticOnly;
    this.localFailures = new Map();
    this.exhaustedResourceSearches = new Map();
    this.observedStatus = null;
    let activeLocalAction = null;
    const emergency = data => ["tac", "death-recovery"].includes(data.source);
    const rememberLocalFailure = data => {
      if (!data.taskId?.startsWith("early-game-") && !data.taskId?.startsWith("preset-")) return;
      const key = activeLocalAction?.id === data.taskId ? activeLocalAction.key : JSON.stringify(data.action);
      this.localFailures.set(key, Date.now() + 45000);
    };
    this.events.on("action-start", ({ task, action }) => {
      if (task?.id?.startsWith("early-game-") || task?.id?.startsWith("preset-")) {
        activeLocalAction = { id: task.id, key: JSON.stringify(action) };
      }
    });
    this.events.on("action-error", rememberLocalFailure);
    this.events.on("action-warning", rememberLocalFailure);
    this.events.on("action-start", data => { if (!emergency(data) && data.task) { const index=data.actionIndex||0;this.continuingTask={...data.task,actions:(data.task.actions||[]).slice(index)};this.resumeExact=true;if(this.lastFailure&&this.lastFailure.taskId!==data.task.id)this.lastFailure=null;if(data.action?.type==="fishbone_mine")this.continuationProgress ||= {};this.persist(); } });
    this.events.on("action-progress", data => {
      if (data.action?.type !== "fishbone_mine" || !["fishbone_layout", "fishbone_main", "fishbone_branch"].includes(data.progress?.phase)) return;
      this.continuationProgress = { ...this.continuationProgress, ...data.progress, updatedAt: Date.now() };
      this.persist();
    });
    this.events.on("action-error", data => {
      if (emergency(data)) return;
      this.lastFailure = { action: data.action, task: data.task || null, taskId: data.taskId || null, error: { code: data.error.code, message: data.error.message, details: data.error.details }, at: Date.now() };
      if (data.task) {
        const actions = data.task.actions || [];
        const index = data.actionIndex ?? actions.indexOf(data.action);
        this.continuingTask = { ...data.task, actions: index >= 0 ? actions.slice(index) : [data.action] };
      }
      this.resumeExact = false;
      this.persist();
    });
    this.events.on("action-warning", data => {
      if (emergency(data)) return;
      if (data.warning?.code === "work_incomplete" && data.task) {
        this.lastFailure = null; this.continuingTask = { ...data.task, actions: [data.action] }; this.resumeExact = true;
      } else {
        const warning = data.warning || {}, key = JSON.stringify([data.action?.type || null, data.action?.params || {}, warning.code || "warning"]);
        const resourceKey = resourceSearchKey(data.action);
        const status = this.observedStatus;
        const details = warning.details || warning.result?.details;
        const position = details?.pos || status?.pos;
        const blockedSearch = warning.code === "resource_unavailable" ||
          (warning.code === "survey_target_unmet" && !Object.values(warning.result?.gained || {}).some(count => count > 0));
        const madeProgress = details?.mined > 0 ||
          Object.values(warning.result?.gained || {}).some(count => count > 0);
        if (resourceKey && blockedSearch &&
            !madeProgress && Array.isArray(position)) {
          this.exhaustedResourceSearches.set(resourceKey, { center: position, dimension: status?.dimension, until: Date.now() + 45000 });
        }
        if (key === this.warningFailureKey) this.warningFailureCount++; else { this.warningFailureKey = key; this.warningFailureCount = 1; }
        this.warningRetryAt = Date.now() + 15000;
        this.resumeExact = false;
        this.lastFailure = { action: data.action, task: data.task || null, taskId: data.taskId || null, error: { code: warning.code, message: warning.message, details: warning }, warning: true, at: Date.now() };
        if (this.warningFailureCount >= 2) {
          this.warningBlocked = { key, code: warning.code, checked: false, at: Date.now() };
          this.continuingTask = null;
          this.events.emit("distribution-blocked", { reason: "repeated_warning", code: warning.code, action: data.action });
        }
      }
      this.persist();
    });
    this.events.on("task-incomplete", data => { if(!emergency(data)&&data.task){this.continuingTask={...data.task,actions:[data.action]};this.continuationProgress={...(this.continuationProgress||{}),...data.result,updatedAt:Date.now()};this.resumeExact=true;this.persist();} });
    this.events.on("action-end", data => {
      if (emergency(data)) return;
      const result = data.result || {};
      if (this.goalSession) {
        const evidence = JSON.stringify(result).slice(0, 1800);
        this.recentGoalSteps.push({ action: data.action, result: evidence });
        this.recentGoalSteps = this.recentGoalSteps.slice(-6);
      }
      if (data.action?.type === "navigation_recover" && result.reached === true && coordinateKey(result.pos)) {
        this.lastNavigationRecovery = { target: coordinateKey(data.action.params?.target), position: coordinateKey(result.pos), at: Date.now() };
      }
      if (data.continuation && data.task) {
        const tail = data.task.actions.slice((data.actionIndex || 0) + 1);
        this.continuingTask = { ...data.task, actions: [data.continuation, ...tail] };
        this.resumeExact = true;
        this.lastFailure = null;
      } else if (data.action?.type === "fishbone_mine" && result.stopReason === "resume_required" && data.task) {
        this.continuingTask = { ...data.task, actions: [{ type: data.action.type, params: data.action.params || {} }] };
        this.continuationProgress = { ...(this.continuationProgress || {}), oresCollected: result.oresCollected, laneId: result.laneId || data.action.params?.laneId || "1", route: result.route || null, updatedAt: Date.now() };
        this.resumeExact = true;
      } else if (data.action?.type === "fishbone_mine" && ["danger", "no_tool", "inventory_full"].includes(result.stopReason)) {
        const tail = data.task?.actions.slice((data.actionIndex || 0) + 1) || [];
        const params = { ...data.action.params };
        if (result.laneId) params.laneId = result.laneId;
        if (result.route?.direction) params.direction = result.route.direction;
        if (data.task) this.continuingTask = { ...data.task, actions: [{ type: "fishbone_mine", params }, ...tail] };
        this.continuationProgress = { ...this.continuationProgress, ...result, updatedAt: Date.now() };
        this.resumeExact = false;
      } else if (data.action?.type === "fishbone_mine" && result.targetReached === true) {
        this.continuationProgress = null;
        const nextActions=(data.task?.actions||[]).slice((data.actionIndex||0)+1);
        this.continuingTask=nextActions.length?{...data.task,actions:nextActions}:null;
        this.resumeExact=nextActions.length>0;
      } else if (!data.taskLast && data.task) {
        const nextActions=(data.task.actions||[]).slice((data.actionIndex||0)+1);this.continuingTask={...data.task,actions:nextActions};this.resumeExact=nextActions.length>0;
      } else if (data.taskLast) {
        this.lastFailure=null;
      }
      this.persist();
    });
    this.events.on("task-complete", ({ taskId }) => { if (this.continuingTask?.id === taskId) { this.continuingTask = null;this.continuationProgress = null;this.resumeExact=false;this.persist(); } });
  }
  async load() {
    if (!this.filePath) return this;
    try {
      const data = JSON.parse(await readFile(this.filePath, "utf8"));
      // A checkpoint from a retired manual session can contain ordinary-looking
      // move/craft actions. Drop that queue before autonomous planning resumes.
      if (data.operatorManual === true || (data.goalSessionId ?? null) !== (this.goalSession?.id ?? null)) return this;
      if (this.goalSession) {
        this.goalComplete = data.goalComplete === true;
        this.recentGoalSteps = (data.recentGoalSteps || []).slice(-6);
      }
      this.currentPlan = data.currentPlan ? {
        ...data.currentPlan,
        tasks: (data.currentPlan.tasks || []).filter(task => !containsRetiredWork(task))
      } : null;
      const retired = containsRetiredWork(data.continuingTask)
        || RETIRED_BUILD_SCRIPTS.has(data.lastFailure?.action?.type)
        || containsRetiredWork(data.lastFailure?.task);
      if (!retired) {
        this.continuingTask = data.continuingTask || null;
        this.continuationProgress = data.continuationProgress || null;
        this.lastFailure = data.lastFailure || null;
        this.warningRetryAt = Number(data.warningRetryAt) || 0;
        this.warningFailureKey = data.warningFailureKey || null;
        this.warningFailureCount = Number(data.warningFailureCount) || 0;
        this.warningBlocked = data.warningBlocked || null;
        this.resumeExact = Boolean(data.resumeExact) && !this.lastFailure;
      }
    }
    catch(error){if(error.code!=="ENOENT")throw error;}
    return this;
  }
  persist() {
    if (!this.filePath) return Promise.resolve();
    // Capture the event's state now. A queued write may run after another action.
    const payload = JSON.stringify({
      version: 1, goalSessionId: this.goalSession?.id, goalComplete: this.goalComplete,
      recentGoalSteps: this.recentGoalSteps, currentPlan: this.currentPlan, continuingTask: this.continuingTask,
      continuationProgress: this.continuationProgress, lastFailure: this.lastFailure,
      resumeExact: this.resumeExact, warningRetryAt: this.warningRetryAt,
      warningFailureKey: this.warningFailureKey, warningFailureCount: this.warningFailureCount,
      warningBlocked: this.warningBlocked, updatedAt: Date.now()
    });
    this.saving = this.saving.catch(() => {}).then(async () => {
      await mkdir(path.dirname(this.filePath), { recursive: true });
      const temporary = this.filePath + ".tmp";
      await writeFile(temporary, payload, "utf8");
      await rename(temporary, this.filePath);
    });
    return this.saving;
  }
  replanAfterFailure(failure) {
    const action = failure?.action || {};
    const target = action.params?.target || action.params?.pos;
    const navigationFailure = ["path_not_found", "navigation_failed", "unreachable", "no_path", "stalled"].includes(failure?.error?.code);
    const tasks = navigationFailure && Array.isArray(target) && target.length === 3
      ? [{ id: "failure-" + randomUUID(), title: "失败后调整路线", goal: "只对明确失败的目标尝试一次安全寻路恢复", failureRecovery: true, actions: [{ type: "navigation_recover", params: { target } }] }]
      : [];
    const plan = { planId: "quick-" + randomUUID(), rationale: "动作失败（" + (failure?.error?.code || "unknown") + "），停止依赖任务并立即重新分发", priorities: ["失败后重新规划"], tasks, createdAt: Date.now(), noThink: true };
    if (tasks.length) this.events.emit("action-recovery-plan", { plan, context: { layer: "distribution", noThink: true, failedAction: action, error: failure?.error } });
    return plan;
  }
  async replan(snapshot, { strategicPlan, execution, nativeState, queuedTasks = [], nextTask = false, repair = false } = {}) {
    const status = snapshot?.status || {};
    this.observedStatus = status;
    const now = Date.now();
    for (const [key, search] of this.exhaustedResourceSearches) {
      if (search.until <= now) this.exhaustedResourceSearches.delete(key);
    }
    const avoidExhaustedSearch = action => {
      const exhausted = this.exhaustedResourceSearches.get(resourceSearchKey(action));
      return exhausted && Date.now() < exhausted.until
        && status.dimension === exhausted.dimension && Array.isArray(status.pos)
        && Math.hypot(...status.pos.map((value, axis) => value - exhausted.center[axis])) <= 8;
    };
    if (distributionSafetyHold(status)) {
      return { tasks: [], rationale: "角色当前由生存或重生流程接管，等待可执行状态", noThink: true };
    }
    if (this.goalSession && nextTask) return { tasks: [], rationale: "等待当前脚本回执" };
    if (this.goalWait && Date.now() < this.goalWait.until && this.goalWait.environment === warningEnvironmentKey(snapshot)) {
      return this.currentPlan;
    }
    if (this.goalComplete) return { tasks: [], rationale: "本轮指定目标已完成" };
    if (this.running) return this.running;
    if (!this.goalSession && !nextTask && !this.resumeExact && this.lastFailure) {
      const now = Date.now();
      for (const [key, until] of this.localFailures) if (until <= now) this.localFailures.delete(key);
      const preset = selectDistributionPreset(snapshot || {}, {
        failure: this.lastFailure, continuation: this.continuingTask, nativeState, now,
        blocked: action => this.localFailures.has(JSON.stringify(action))
      });
      if (preset?.hold) return { tasks: [], rationale: preset.hold, preset: preset.id, noThink: true };
      if (preset?.id === "cave-resume" && this.warningFailureCount >= 2 && this.warningRetryAt > now) {
        return { tasks: [], rationale: "矿洞反复报告同一威胁，等待下一次确认", preset: preset.id, noThink: true };
      }
      if (preset) {
        const raw = { rationale: preset.title, tasks: [{ ...preset.task, title: preset.title, id: `preset-${preset.id}`, failureRecovery: true }] };
        const plan = normalizeNativePlan(raw);
        plan.localPolicy = true;
        plan.preset = preset.id;
        this.currentPlan = plan;
        this.running = this.persist().then(() => {
          this.events.emit("distribution-output", { raw, plan, context: { layer: "distribution", localPolicy: true, preset: preset.id } });
          return plan;
        }).finally(() => { this.running = null; });
        return this.running;
      }
    }
    const y = Number(status.pos?.[1]);
    const currentType = execution?.currentAction?.type || execution?.activeTask?.actions?.[0]?.type || this.continuingTask?.actions?.[0]?.type;
    const undergroundWork = new Set(["fishbone_mine", "explore_cave", "mine_vein", "staircase_down"]);
    const inventory = snapshot?.inventory || {};
    const carried = [...(inventory.items || []), inventory.held, inventory.offhand].filter(Boolean).map(item => item.name || "");
    const hasTools = carried.some(item => /_(pickaxe|axe|sword)$/.test(item));
    const hasArmor = Object.values(inventory.armor || {}).some(item => item?.name && /_(helmet|chestplate|leggings|boots)$/.test(item.name));
    const injuredAndUnequipped = Number(status.health) < 10 && !hasTools && !hasArmor;
    if (!this.goalSession && !this.earlyGame && (status.is_day === false || injuredAndUnequipped) && Number.isFinite(y) && y >= 40 && !undergroundWork.has(currentType)) {
      const columns = snapshot?.spatial?.columns || [];
      const escape = columns.find(column => column.known && column.walkable && column.direction);
      const direction = escape?.direction || "z";
      const reason = status.is_day === false ? "夜间停止地表游荡，沿已验证落脚方向下行到地下；夜晚继续用于采矿" : "低血且没有工具/护甲，先从地表下到有遮蔽的位置，避免在刷怪区停留或继续尝试采集";
      const plan = normalizeNativePlan({ rationale: reason, priorities: ["离开地表危险区"], tasks: [{ id: "surface-to-underground", title: "离开地表危险区", goal: "沿相邻安全列下行并脱离地表刷怪区", actions: [{ type: "staircase_down", params: { direction, steps: 8 } }] }] });
      this.currentPlan = plan;
      this.events.emit("distribution-output", { raw: plan, plan, context: { layer: "distribution", nightPolicy: true } });
      await this.persist();
      return plan;
    }
    const hasAuthoritativeContinuation = Boolean(this.continuingTask && this.resumeExact);
    const healingDeferred = !nextTask && canContinueWithoutHealing(status, nativeState);
    const edible = /^(?:bread|apple|golden_apple|cooked_|baked_potato|potato|carrot|beetroot|melon_slice|sweet_berries|glow_berries|dried_kelp|honey_bottle|cookie|pumpkin_pie|rotten_flesh|chorus_fruit)/;
    const carriedItems = snapshot?.inventory?.items || [];
    const hasFood = carriedItems.some(item => edible.test(String(item.name || "").replace(/^minecraft:/, "")));
    const current = snapshot?.status?.pos;
    const origin = snapshot?.spatial?.origin;
    const markers = Object.entries(snapshot?.blocks?.blocks || {})
      .filter(([name, block]) => ["trial_spawner", "vault"].includes(name) && Array.isArray(block.nearest) && Number(block.dist) <= 20)
      .map(([, block]) => block.nearest);
    if (healingDeferred && Number(status.health) < 10 && !hasFood && current?.length === 3 && origin?.length === 3 && markers.length) {
      const hostile = snapshot?.status?.nearest_hostile?.pos || snapshot?.entities
        ?.filter(entity => ["hostile", "monster"].includes(entity.type) && Array.isArray(entity.pos))
        .sort((a, b) => Number(a.dist) - Number(b.dist))[0]?.pos;
      const threats = [...markers, ...(Array.isArray(hostile) ? [hostile] : [])];
      const exits = (snapshot.spatial?.columns || []).filter(column => column.known && column.walkable && Math.abs(column.dx) + Math.abs(column.dz) === 1);
      exits.sort((a, b) => {
        const score = column => threats.reduce((total, point) => {
          const from = Math.hypot(current[0] - point[0], current[2] - point[2]);
          const to = Math.hypot(origin[0] + column.dx - point[0], origin[2] + column.dz - point[2]);
          return total + to - from;
        }, 0);
        return score(b) - score(a);
      });
      if (exits.length) {
        const exit = exits[0];
        const target = [origin[0] + exit.dx, origin[1], origin[2] + exit.dz];
        const plan = normalizeNativePlan({
          rationale: "低血且无食物时，从试炼结构沿已验证可走格撤离",
          priorities: ["确定性脱离试炼结构"],
          tasks: [{ id: "trial-structure-exit", title: "沿安全落脚点离开试炼结构", actions: [{ type: "move_to", params: { target, construct: false } }] }]
        });
        this.currentPlan = plan;
        this.events.emit("distribution-output", { raw: plan, plan, context: { layer: "distribution", localPolicy: true, exitTarget: target } });
        await this.persist();
        return plan;
      }
    }
    if (!this.goalSession && this.earlyGame && !nextTask && !hasAuthoritativeContinuation &&
        (!this.warningBlocked || this.warningBlocked.code === "resource_unavailable" || this.programmaticOnly)) {
      for (const [key, until] of this.localFailures) if (until <= Date.now()) this.localFailures.delete(key);
      const task = selectEarlyGameWork(snapshot, nativeState, new Set(this.localFailures.keys()), avoidExhaustedSearch);
      if (task) {
        const plan = normalizeNativePlan({ rationale: task.title, priorities: [task.title], tasks: [{ ...task, id: "early-game" }] });
        plan.localPolicy = true;
        if (this.programmaticOnly) plan.programmaticOnly = true;
        this.currentPlan = plan;
        this.events.emit("distribution-output", { raw: plan, plan, context: { layer: "distribution", localPolicy: true } });
        await this.persist();
        return plan;
      }
    }
    // In the native runtime, an empty local plan is a deliberate result. Do
    // not fall through to the model after a failed action or an exhausted
    // local policy: that turns transient geometry/tool failures into an
    // unbounded model-retry loop. Authoritative continuations above remain
    // eligible and are resumed by the normal continuation path below.
    if (this.programmaticOnly && (nextTask || !hasAuthoritativeContinuation)) {
      const plan = normalizeNativePlan({
        rationale: this.lastFailure
          ? `本地规则暂时无法安全恢复 ${this.lastFailure.error?.code || "当前动作"}，等待新的环境变化`
          : "当前没有可由本地规则安全执行的任务，等待新的环境变化",
        priorities: ["等待新的环境观测"],
        tasks: []
      });
      plan.localPolicy = true;
      plan.programmaticOnly = true;
      this.currentPlan = plan;
      this.events.emit("distribution-output", { raw: plan, plan, context: { layer: "distribution", localPolicy: true, programmaticOnly: true } });
      await this.persist();
      return plan;
    }
    if (this.warningRetryAt > Date.now() && !hasAuthoritativeContinuation && !repair) return { planId: `hold-warning-${this.warningFailureCount}`, rationale: "等待下一次修复分发", tasks: [], createdAt: Date.now(), noThink: true };
    if (this.warningBlocked) {
      const currentEnvironment = warningEnvironmentKey(snapshot);
      if (this.warningBlocked.environmentKey && currentEnvironment !== this.warningBlocked.environmentKey) {
        this.warningBlocked = null; this.warningFailureCount = 0; this.warningFailureKey = null; this.warningRetryAt = 0;
      } else if (!hasAuthoritativeContinuation) {
        this.warningBlocked.environmentKey ||= currentEnvironment;
      }
    }
    this.lastRunAt = Date.now();
    this.running = (async () => {
      const resumeAfterProtection = healingDeferred && this.lastFailure?.error?.code === "survival_priority"
        && this.continuingTask?.actions?.[0]?.type !== "navigation_recover";
      if (snapshot?.status?.alive !== false && this.continuingTask && !nextTask
          && ((this.resumeExact && !this.lastFailure) || resumeAfterProtection)) {
        const task = this.continuingTask;
        if (resumeAfterProtection) this.lastFailure = null;
        const plan = { planId: `resume-${task.id}-${randomUUID()}`, rationale: "继续上次中断的原任务，并从已记录进度接续", priorities: ["保持原任务"], tasks: [{ ...task, actions: task.actions }], createdAt: Date.now() };
        this.currentPlan=plan;this.resumeExact=false;this.events.emit("distribution-output",{raw:plan,plan,context:{layer:"distribution",taskContinuity:{mode:"continue_incomplete",activeTask:task},continuationProgress:this.continuationProgress},resumed:true});await this.persist();return plan;
      }
      if (!this.goalSession && healingDeferred && snapshot.status.on_ground && !this.resumeExact
          && !(snapshot.inventory?.items || []).some(item => /_(log|stem|planks|pickaxe)$/.test(item.name))
          && Object.entries(snapshot.blocks?.blocks || {}).some(([name, block]) => /_log$/.test(name) && block.dist <= 12)
          && !avoidExhaustedSearch({ type: "chop_tree" })
          && !(this.lastFailure?.action?.type === "chop_tree" && this.lastFailure.error?.code !== "survival_priority")) {
        const plan = normalizeNativePlan({
          rationale: "回血条件不足，按开局流程就近采木",
          tasks: [{ title: "采集附近的原木", actions: [{ type: "chop_tree", params: { targetCount: 8, radius: 12, exploreSteps: 0 } }] }]
        });
        this.currentPlan = plan;
        this.events.emit("distribution-output", { raw: plan, plan, context: { layer: "distribution" } });
        await this.persist();
        return plan;
      }
      if (this.programmaticOnly) return { tasks: [], rationale: "等待新的环境变化以恢复任务", noThink: true };
      if (this.modelBlocked && (this.modelBlocked.code === "llm_budget_exhausted" || Date.now() < this.modelBlocked.retryAt)) {
        return { tasks: [], rationale: this.modelBlocked.message, budgetBlocked: true };
      }
      const failedTask = this.lastFailure?.at && Date.now() - this.lastFailure.at < 120000 ? this.lastFailure.task : null;
      // A newly started continuation is authoritative even when a previous
      // warning is still retained for reflection. Otherwise the stale warning
      // changes the context to repair_and_continue and the model may emit an
      // empty plan while the executor is idle, leaving the queue asleep.
      const continuing = Boolean(this.continuingTask && this.resumeExact);
      const activeTask = execution?.activeTask || (continuing ? this.continuingTask : failedTask || this.continuingTask);
      const continuityMode = nextTask ? "plan_next" : continuing ? "continue_incomplete" : failedTask ? "repair_and_continue" : this.continuingTask ? "continue_incomplete" : "reassess";
      const measuredAt = Date.now(); let measuredSuccess = false, measuredError = null, inputChars = 0;
      try {
        const inventoryBrief = this.inventoryBrief ? await this.inventoryBrief(snapshot?.inventory) : null;
        const scriptCatalog = { ...SCRIPT_CATALOG };
        if (!this.isChatEnabled()) delete scriptCatalog.chat;
        const context = buildDistributionContext({ snapshot, strategicPlan, execution, nativeState, queuedTasks, scriptCatalog, activeTask, failedTask, continuityMode, continuationProgress: this.continuationProgress, memory: this.memory.snapshot(), memoryArchive: this.memoryArchive.contextSnapshot(), lastFailure: this.lastFailure, inventoryBrief, progressLedger: this.progressLedger });
        if (this.goalSession) {
          context.requestedGoal = this.goalSession.planningGoal;
          context.recentGoalSteps = this.recentGoalSteps;
          context.nearbyEntities = (snapshot.entities || []).slice(0, 20).map(({ id, name, pos }) => ({ id, name, pos }));
        }
        inputChars = JSON.stringify({ context, activePlan: compactDistributionPlan(this.currentPlan) }).length;
        this.events.emit("distribution-input", { context, activePlan: compactDistributionPlan(this.currentPlan) });
        if (typeof this.provider?.createAutomationPlan !== "function") throw Object.assign(new Error("Distribution 模型未接入，无法分发自动化任务；请检查模型配置"), { code: "llm_not_configured" });
        const raw = await this.provider.createAutomationPlan({ context, activePlan: compactDistributionPlan(this.currentPlan), noThink: repair || Boolean(this.lastFailure), chatEnabled: this.isChatEnabled() });
        const confirmedGoal = this.goalSession && raw.goalComplete === true && raw.tasks?.length === 0 && this.recentGoalSteps.length > 0;
        if (!this.isChatEnabled()) for (const task of raw.tasks || []) task.actions = (task.actions || []).filter(action => action.type !== "chat");
        if (!this.isChatEnabled()) raw.tasks = (raw.tasks || []).filter(task => task.actions?.length);
        const plan = normalizeNativePlan(raw);
        const remainingTasks = plan.tasks.filter(task => !task.actions.some(avoidExhaustedSearch));
        if (remainingTasks.length < plan.tasks.length) {
          plan.tasks = remainingTasks;
          plan.rationale += " 附近同类资源刚搜索过，请更换区域或安排其他工作。";
        }
        const priorMining = this.continuingTask?.actions?.[0];
        const laneId = priorMining?.params?.laneId || priorMining?.params?.anchor || "1";
        const checkpoint = this.continuationProgress;
        const route = checkpoint?.laneId === laneId && checkpoint.mainStep > 0
          ? checkpoint : nativeState?.fishboneRoutes?.[`fishbone:${laneId}`];
        if (!nextTask && this.lastFailure?.action?.type === "fishbone_mine" && priorMining?.type === "fishbone_mine"
            && route?.phase !== "complete" && route?.mainStep > 0 && (route.dimension || "overworld") === (status.dimension || "overworld")) {
          for (const task of plan.tasks) {
            task.actions = task.actions.filter(action => !["staircase_up", "staircase_down", "bridge_to", "pillar", "navigation_recover"].includes(action.type));
            const resume = task.actions.findIndex(action => action.type === "fishbone_mine");
            if (resume !== -1) task.actions.splice(resume, task.actions.length - resume, {
              type: "fishbone_mine", params: { ...priorMining.params, laneId, direction: route.direction }
            }, ...this.continuingTask.actions.slice(1));
          }
          plan.tasks = plan.tasks.filter(task => task.actions.length);
          const resumeTask = plan.tasks.findIndex(task => task.actions.some(action => action.type === "fishbone_mine"));
          if (resumeTask !== -1) plan.tasks.length = resumeTask + 1;
        }
        if (this.lastNavigationRecovery && Date.now() - this.lastNavigationRecovery.at < 60000
            && coordinateKey(snapshot?.status?.pos) === this.lastNavigationRecovery.position) {
          let skipped = 0;
          for (const task of plan.tasks) {
            const before = task.actions.length;
            task.actions = task.actions.filter(action => action.type !== "navigation_recover"
              || coordinateKey(action.params?.target) !== this.lastNavigationRecovery.target);
            skipped += before - task.actions.length;
          }
          plan.tasks = plan.tasks.filter(task => task.actions.length);
          if (skipped) plan.rationale += " 已过滤刚在同一位置完成的无位移导航恢复，直接继续可执行工作。";
        }
        if (!this.goalSession && this.lastFailure?.action?.type === "staircase_up" && this.lastFailure?.error?.code === "missing_item") {
          const params = this.lastFailure.action.params || {};
          const direction = ["x", "-x", "z", "-z"].includes(params.direction) ? params.direction : "x";
          for (const task of plan.tasks || []) {
            task.actions = task.actions.filter(action => !(action.type === "mine_vein" && (action.params?.types || []).some(type => ["stone", "deepslate", "andesite", "cobblestone", "cobbled_deepslate"].includes(String(type).replace(/^minecraft:/, "")))));
          }
          plan.tasks = (plan.tasks || []).filter(task => task.actions.length);
          const hasAscent = plan.tasks.some(task => task.actions.some(action => action.type === "staircase_up"));
          if (!hasAscent) {
            plan.tasks.unshift({ id: `natural-ascent-${randomUUID()}`, title: "沿天然台阶上行", goal: "从当前地形选择有实体支撑的方向向上开挖，不采石料垫脚", actions: [{ type: "staircase_up", params: { direction, steps: 2 } }] });
          }
          plan.rationale = "向上优先沿有支撑的地形开挖，不为垫脚任务另采石料";
        }
        const stalledWarning = this.warningBlocked;
        if (stalledWarning) {
          const repeatsFailure = action => JSON.stringify([action.type, action.params || {}, stalledWarning.code]) === stalledWarning.key;
          const firstBlocked = plan.tasks.findIndex(task => task.actions.some(repeatsFailure));
          if (firstBlocked >= 0) {
            plan.tasks = plan.tasks.slice(0, firstBlocked);
            plan.rationale += " 已拦截相同失败动作及依赖它的后续步骤。";
            this.warningRetryAt = Date.now() + 15000;
          }
        }
        if (this.goalSession) {
          this.goalComplete = Boolean(confirmedGoal);
          this.goalWait = !this.goalComplete && !plan.tasks.length
            ? { environment: warningEnvironmentKey(snapshot), until: Date.now() + 60000 }
            : null;
        }
        this.modelBlocked = null;this.currentPlan = plan;this.events.emit("distribution-output", { raw, plan, context });await this.persist();measuredSuccess=true;return plan;
      } catch (error) { if (/^llm_budget_/.test(error.code || "")) this.modelBlocked={code:error.code,message:error.message,retryAt:Date.now()+30000};measuredError=error;this.events.emit("distribution-error", { error, context: { layer: "distribution", taskContinuity: { mode: continuityMode, activeTask: compactDistributionPlan({ tasks: activeTask ? [activeTask] : [] })?.tasks[0] || null } } });throw error; }
      finally { this.events.emit("distribution-measured", { durationMs: Date.now() - measuredAt, inputChars, success: measuredSuccess, errorCode: measuredError?.code }); }
    })().finally(() => { this.running = null; });
    return this.running;
  }
}
