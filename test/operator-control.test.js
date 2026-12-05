import test from "node:test";
import assert from "node:assert/strict";
import { interpretOperator } from "../src/native/operator-control.js";
import { createRuntime } from "../src/runtime.js";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";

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

test("spectator keeps control through idle, threats and restart until explicit release", async () => {
  const dir = await mkdtemp(path.join(tmpdir(), "operator-runtime-"));
  const config = { api:{}, debug:{enabled:false}, llm:{}, intervals:{observationMs:60000},
    timing:{filePath:null,journalPath:null} };
  for (const key of ["routes","memory","memoryArchive","reflection","progress","runtimeState","distributionState"])
    config[key] = {filePath:path.join(dir,key+".json")};
  const api = Object.fromEntries(["login","connect","stop","disconnect","logout","inventory","getEntities","findBlocks","events"]
    .map(name => [name, async () => ({result:{}})]));
  api.status = async () => ({result:{username:"Alch",ready:true,alive:true,pos:[0,64,0],dimension:"overworld"}});
  let runtime, monitor, dispatches=0;
  const jobs=[], attackTargets=[];
  async function start() {
    runtime=createRuntime({config,api});
    runtime.executor.bridge.check=async () => {};
    runtime.executor.bridge.run=(job, params) => {
      jobs.push(job);
      if (job === "jump_attack") attackTargets.push(params.entity_id);
      return {promise:Promise.resolve({state:{},result:{}}),cancel:async()=>{}};
    };
    runtime.executor.bridge.monitor=callback => { monitor=callback; return {send(){},close(){}}; };
    runtime.distribution.replan=async () => {dispatches++;return null;};
    runtime.strategy.replan=async () => null;
    await runtime.start({requireCredentials:false});
  }
  try {
    await start();
    await runtime.operatorCommand({mode:"spectator",operation:"walk",target:[1,64,0],dimension:"overworld"});
    const before=dispatches;
    await new Promise(resolve=>setTimeout(resolve,100));
    assert.ok(jobs.includes("move_to"));
    assert.equal(runtime.debug.store.snapshot().operatorManual,true);
    assert.equal(dispatches,before);
    await runtime.stop();
    await start();
    assert.equal(runtime.debug.store.snapshot().operatorManual,true);
    await monitor({urgent:true,kind:"creeper"});
    runtime.events.emit("native-idle",{});
    await new Promise(resolve=>setTimeout(resolve,100));
    assert.equal(dispatches,before);
    assert.ok(!jobs.includes("survive"));
    const entities = [
      { id: 9, name: "zombie", pos: [1,64,0] },
      { id: 7, name: "player", pos: [2,64,0] },
      { id: 8, name: "skeleton", pos: [1,84,0] },
      { id: 6, name: "skeleton", pos: [7,64,0], visible: false }
    ];
    runtime.worldModel.latest.entities = entities;
    const hurt = damage => runtime.worldModel.events.emit("game-event", {type:"hurt", ...damage});
    await monitor({urgent:true,kind:"combat",params:{entity_id:9}});
    hurt({source:"fall",likely_attacker:{id:9}});
    hurt({source_entity:{id:8}});
    hurt({source_entity:{id:6}});
    await new Promise(resolve=>setImmediate(resolve));
    assert.deepEqual(attackTargets, []);
    hurt({source_entity:{id:7},likely_attacker:{id:9}});
    hurt({source_entity:{id:7}});
    await new Promise(resolve=>setImmediate(resolve));
    assert.deepEqual(attackTargets, [7]);
    assert.equal(runtime.executor.paused,false);
    assert.equal(runtime.debug.store.snapshot().operatorManual,true);
    assert.equal(dispatches,before);
    await runtime.operatorCommand({mode:"release"});
    runtime.events.emit("native-idle",{});
    await new Promise(resolve=>setTimeout(resolve,100));
    assert.ok(dispatches>before);
  } finally {
    await runtime?.stop();
    await rm(dir,{recursive:true,force:true});
  }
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
