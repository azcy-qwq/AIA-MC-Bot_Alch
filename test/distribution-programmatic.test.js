import test from "node:test";
import assert from "node:assert/strict";
import { EventBus } from "../src/core/events.js";
import { NativeDistribution } from "../src/native/distribution.js";

function snapshot(items = []) {
  return {
    observedAt: Date.now(),
    status: { ready: true, alive: true, on_ground: true, in_water: false, health: 20, dimension: "overworld", pos: [0.5, 64, 0.5], is_day: true },
    inventory: { items, empty_slots: 8 },
    entities: [],
    spatial: { origin: [0, 64, 0], dimension: "overworld", observedAt: Date.now(), columns: [] }
  };
}

function create(provider) {
  return new NativeDistribution({
    provider,
    eventBus: new EventBus(),
    memory: { snapshot: () => ({}) },
    memoryArchive: { contextSnapshot: () => ({}) },
    filePath: null,
    earlyGame: true,
    programmaticOnly: true
  });
}

test("programmatic Distribution never falls through to the model when local rules have no task", async () => {
  let calls = 0;
  const distribution = create({ createAutomationPlan: async () => { calls++; throw new Error("model must not be called"); } });
  const plan = await distribution.replan(snapshot([]), { repair: true });
  assert.equal(calls, 0);
  assert.equal(plan.programmaticOnly, true);
  assert.ok(plan.tasks.every(task => task.actions.every(action => action.type !== "pillar")));
});

test("a missing-tool warning still permits deterministic tool repair", async () => {
  let calls = 0;
  const distribution = create({ createAutomationPlan: async () => { calls++; throw new Error("model must not be called"); } });
  const action = { type: "staircase_up", params: { direction: "z", steps: 4 } };
  distribution.lastFailure = { action, task: { id: "old", actions: [action] }, error: { code: "missing_tool" }, at: Date.now() };
  distribution.warningBlocked = { code: "missing_tool", key: JSON.stringify([action.type, action.params, "missing_tool"]) };
  const plan = await distribution.replan(snapshot([
    { name: "iron_ingot", count: 3 }, { name: "stick", count: 2 }, { name: "crafting_table", count: 1 }
  ]));
  assert.equal(calls, 0);
  assert.ok(plan.tasks[0].actions.some(item => item.type === "workshop" || item.type === "craft"));
  assert.equal(plan.tasks.some(task => task.actions.some(item => item.type === "pillar")), false);
});
