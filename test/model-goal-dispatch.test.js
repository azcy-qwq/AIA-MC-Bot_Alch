import assert from "node:assert/strict";
import test from "node:test";
import { mkdtemp, rm } from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import { EventBus } from "../src/core/events.js";
import { NativeDistribution } from "../src/native/distribution.js";
import { NativeBridge } from "../src/native/bridge.js";

test("a goal round dispatches an open-only chest script, observes its receipt and stays finished after restart", async () => {
  const dir = await mkdtemp(path.join(os.tmpdir(), "alch-goal-"));
  const events = new EventBus();
  const requests = [], calls = [];
  const target = [1, 64, 0];
  const status = { alive: true, ready: true, health: 20, on_ground: true, dimension: "the_nether", pos: [.5, 64, .5] };
  const snapshot = { status, inventory: { items: [] }, entities: [] };
  const goalSession = { id: "round-a", planningGoal: "只打开最近的箱子" };
  const provider = { async createAutomationPlan({ context }) {
    requests.push(context);
    assert.equal(context.requestedGoal, goalSession.planningGoal);
    assert.ok(context.scriptCatalog.open_chest);
    if (context.recentGoalSteps.length) {
      assert.equal(JSON.parse(context.recentGoalSteps.at(-1).result).opened, true);
      return { tasks: [], goalComplete: true };
    }
    return { tasks: [{ title: "打开箱子", actions: [{ type: "open_chest", params: { target } }] }] };
  } };
  const options = { goalSession, provider, eventBus: events, earlyGame: true, memory: { snapshot: () => ({}) },
    memoryArchive: { contextSnapshot: () => ({}) }, filePath: path.join(dir, "dispatch.json") };
  const api = { async request(url, { body }) {
    calls.push(url);
    if (url === "/status") return { ok: true, result: status };
    if (url === "/get_block") return { ok: true, result: { name: "chest" } };
    if (url === "/window/view") {
      assert.deepEqual(body.target.pos, target);
      return { ok: true, result: { sections: { container: [] } } };
    }
    throw new Error("Unexpected game API " + url);
  } };
  const bridge = new NativeBridge({ api, stateFile: path.join(dir, "native.json") });
  try {
    const d = new NativeDistribution(options);
    const [task] = (await d.replan(snapshot)).tasks;
    const [action] = task.actions;
    const outcome = await bridge.run(action.type, action.params).promise;
    events.emit("action-end", { task, action, taskLast: true, result: outcome.result });
    assert.deepEqual((await d.replan(snapshot)).tasks, []);
    assert.ok(d.goalComplete);
    const loaded = await new NativeDistribution(options).load();
    await loaded.replan(snapshot);
    assert.equal(requests.length, 2);
    assert.equal(calls.filter(url => url === "/window/view").length, 1);
    assert.equal(calls.includes("/window/act"), false);
    const next = await new NativeDistribution({ ...options, goalSession: { ...goalSession, id: "round-b" } }).load();
    assert.equal(next.goalComplete, false);
    assert.deepEqual(next.recentGoalSteps, []);
  } finally {
    bridge.close();
    await rm(dir, { recursive: true, force: true });
  }
});
