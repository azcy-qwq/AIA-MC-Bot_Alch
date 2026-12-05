import assert from "node:assert/strict";
import test from "node:test";
import { mkdtemp, rm } from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import { NativeBridge } from "../src/native/bridge.js";
import { spectatorOrder } from "../src/native/operator-control.js";

for (const scenario of ["incoming", "embedded", "no shield", "missing material", "lost placement", "displaced", "obstruction", "wrong height", "wrong dimension", "cancel"]) {
  test("spectator guarded bridge: " + scenario, async () => {
    const dir = await mkdtemp(path.join(os.tmpdir(), "mc-guarded-bridge-"));
    let pos = [.5,64,.5], placed = false, scans = 0;
    const calls = [], looks = [], moves = [], postures = [];
    const shield = scenario !== "no shield";
    const status = () => ({username:"Alch", dimension:"overworld", ready:true, alive:true, on_ground:true, pos});
    let startedGuard;
    const guardReady = new Promise(resolve => { startedGuard = resolve; });
    const api = {async stop() { calls.push("stop"); }, async request(url, {body,signal}) {
      calls.push(url);
      if (url === "/status") return {result:status()};
      if (url === "/inventory") return {result:{items:[
        ...(shield ? [{name:"shield",slot:45,count:1}] : []),
        ...(scenario === "missing material" ? [] : [{name:"cobbled_deepslate",count:4,slot:9}])
      ]}};
      if (url === "/get_block") {
        const [x,y,z] = body.pos;
        let name = "air";
        if (z === 0 && y === 63) name = x === 1 ? (placed ? "cobbled_deepslate" : "air") : "stone";
        if (scenario === "obstruction" && x === 1 && y === 65) name = "obsidian";
        return {result:{name}};
      }
      if (url === "/posture") {
        postures.push(body);
        return {result:{sneaking:!!body.sneak, blocking:!!body.shield}};
      }
      if (url === "/get_entities") {
        assert.ok(shield && body.types.includes("arrow"));
        scans++;
        if (scenario === "cancel") {
          startedGuard();
          await new Promise((_,reject) => signal.addEventListener("abort", () => reject(new Error("aborted")), {once:true}));
        }
        const moving = scenario === "incoming" && scans <= 2;
        return {result:{entities:moving || scenario === "embedded" ?
          [{id:9,name:"arrow",pos:[moving ? 8-scans : 5,65,.5]}] : []}};
      }
      if (url === "/look") { looks.push(body); return {result:{}}; }
      if (url === "/place") {
        assert.deepEqual(body,{item:"cobbled_deepslate",pos:[1,63,0]});
        if (scenario === "incoming") assert.equal(looks.length,2);
        placed = scenario !== "lost placement";
        if (scenario === "displaced") pos = [.5,62,.5];
        return {result:{}};
      }
      if (url === "/move_to") {
        assert.ok(placed);
        moves.push(body.x);
        pos = [body.x,body.y,body.z];
        return {result:{pos}};
      }
      throw new Error("unexpected " + url);
    }};
    const bridge = new NativeBridge({api, executable:process.env.NATIVE_TEST_EXE, stateFile:path.join(dir,"state.json")});
    try {
      const target = [2,scenario === "wrong height" ? 65 : 64,0];
      const {plan} = spectatorOrder({operation:"bridge",target,dimension:"overworld"},status());
      const [action] = plan.tasks[0].actions;
      assert.equal(action.type,"bridge_to");
      if (scenario === "wrong dimension") action.params.dimension = "the_nether";
      const job = bridge.run(action.type,action.params);
      if (scenario === "cancel") {
        await guardReady;
        await job.cancel();
        await assert.rejects(job.promise,{code:"cancelled"});
        assert.deepEqual(calls.slice(-2),["stop","/posture"]);
      } else if (["wrong height","wrong dimension","lost placement"].includes(scenario)) {
        const code = {"wrong height":"bad_args","wrong dimension":"dimension_mismatch","lost placement":"place_not_applied"}[scenario];
        await assert.rejects(job.promise,{code});
      } else if (["missing material","displaced","obstruction"].includes(scenario)) {
        assert.equal((await job.promise).result.code,scenario === "missing material" ? "missing_item" : "unsafe_navigation");
      } else {
        assert.deepEqual((await job.promise).result,{reached:true,pos:target,placed:1});
        assert.deepEqual(moves,[1.5,2.5]);
        assert.equal(looks.length,scenario === "incoming" ? 2 : scenario === "embedded" ? 1 : 0);
      }
      if (!["incoming","embedded","no shield"].includes(scenario)) assert.deepEqual(moves,[]);
      assert.deepEqual(postures,scenario.startsWith("wrong ") ? [] : [{sneak:true,shield},{}]);
    } finally { bridge.close(); await rm(dir,{recursive:true,force:true}); }
  });
}
