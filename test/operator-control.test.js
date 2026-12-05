import test from "node:test";
import assert from "node:assert/strict";
import { interpretOperator } from "../src/native/operator-control.js";

const inspect = { title: "检查状态", actions: [{ type: "inspect_state", params: {} }] };
function interpret(mode, response, text = "检查当前状态") {
  const provider = { complete(layer, system, request) {
    assert.equal(layer, "operator");
    assert.equal(request.mode, mode);
    return response;
  } };
  return interpretOperator({ provider, mode, text, execution: {}, chatEnabled: false });
}

test("asking cannot dispatch tasks or replace strategy even if the model includes them", async () => {
  const result = await interpret("ask", { reply: "满血", strategy: { mission: "采矿" }, tasks: [inspect] });
  assert.deepEqual(result, { reply: "满血" });
});

test("operator edits strategy and dispatches the specified native action", async () => {
  const result = await interpret("control", { reply: "检查背包", strategy: { mission: "准备铁套" }, tasks: [inspect] });
  assert.equal(result.strategy.mission, "准备铁套");
  assert.deepEqual(result.plan.tasks[0].actions, inspect.actions);
});

test("control rejects unknown and disabled scripts before replacing the current work", async () => {
  for (const type of ["unknown", "chat"]) {
    await assert.rejects(interpret("control", { reply: "执行", tasks: [{ actions: [{ type }] }] }), /脚本/);
  }
});
