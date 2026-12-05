import test from "node:test";
import assert from "node:assert/strict";
import { mkdtemp, rm, writeFile } from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import { NativeBridge } from "../src/native/bridge.js";

for (const { label, target, gap } of [
  { label: "directly underfoot", target: [0, 63, 0] },
  { label: "exposed beside the floor", target: [0, 63, 1] },
  { label: "above a gap", target: [0, 63, 0], gap: true }
]) for (const operation of ["vein", "dig"]) test("spectator " + operation + " " + label, async () => {
  const block = operation === "dig" ? "cobblestone" : "deepslate_diamond_ore";
  const dir = await mkdtemp(path.join(os.tmpdir(), "mc-floor-ore-"));
  let pos = [.5, 64, .5], mined = false;
  const moves = [];
  const pick = { name: "iron_pickaxe", count: 1, slot: 36 };
  const api = { async request(url, { body = {} }) {
    let result;
    if (url === "/status") result = { username: "Alch", alive: true, ready: true, health: 20, pos, dimension: "overworld", on_ground: true, held: pick };
    else if (url === "/inventory") result = { items: [pick, { name: "diamond", count: Number(mined) }], held: pick, empty_slots: 25 };
    else if (url === "/get_block") {
      const [x, y, z] = body.pos;
      let name = y < 64 ? "deepslate" : "air";
      if (gap && x === 0 && z === 0 && y < 63) name = "air";
      if (String(body.pos) === String(target)) name = mined ? "air" : block;
      result = { name, diggable: true };
    } else if (url === "/move_to") {
      pos = [body.x, body.y, body.z];
      moves.push(pos);
      result = {};
    } else if (url === "/dig") {
      assert.deepEqual(body.pos, target);
      assert.equal(mined, false);
      assert.equal(body.collect, false);
      assert.equal(moves.length, gap && operation === "vein" ? 1 : 0);
      if (gap && operation === "vein") assert.notDeepEqual(pos.map(Math.floor), [0, 64, 0]);
      mined = true;
      result = {};
    } else throw new Error("unexpected " + url);
    return { ok: true, result };
  } };
  const bridge = new NativeBridge({ api, stateFile: path.join(dir, "state.json"), executable: process.env.NATIVE_TEST_EXE });
  try {
    const outcome = await bridge.run("mine_vein", { spectatorOperation: operation, dimension: "overworld", target, block }).promise;
    assert.equal(outcome.result.mined, 1);
  } finally { bridge.close(); await rm(dir, { recursive: true, force: true }); }
});

test("spectator vein checks overlapping diagonals once and still collects both ores", async t => {
  const dir=await mkdtemp(path.join(os.tmpdir(),"mc-connected-vein-"));
  const seed=[0,63,0], next=[1,64,0], pick={name:"iron_pickaxe",slot:36,count:1};
  const ores=new Set([seed.join(","),next.join(",")]), cuts=[], probes=[];
  const api={async request(url,{body={}}){
    const key=body.pos?.join(",");
    if(url==="/status")return {result:{username:"Alch",alive:true,ready:true,on_ground:true,pos:[.5,64,.5],dimension:"overworld"}};
    if(url==="/inventory")return {result:{items:[pick,{name:"diamond",count:cuts.length}],held:pick}};
    if(url==="/get_block"){
      probes.push(key);
      return {result:{name:ores.has(key)?"diamond_ore":cuts.includes(key)||body.pos[1]>=64?"air":"stone",diggable:true}};
    }
    if(url==="/dig"){assert.ok(ores.delete(key));cuts.push(key);return {result:{dug:"diamond_ore"}};}
    throw new Error("unexpected "+url);
  }};
  const bridge=new NativeBridge({api,executable:process.env.NATIVE_TEST_EXE,stateFile:path.join(dir,"state.json")});
  try {
    const out=await bridge.run("mine_vein",{spectatorOperation:"vein",dimension:"overworld",target:seed,block:"diamond_ore"}).promise;
    assert.equal(out.result.mined,2);
    assert.deepEqual(cuts,[seed.join(","),next.join(",")]);
    t.diagnostic(probes.length+" block reads for two ores");
    assert.equal(probes.filter(p=>p==="0,64,1").length,1);
  } finally {bridge.close();await rm(dir,{recursive:true,force:true});}
});

for (const error of [null, "out_of_reach"]) test("spectator overhead click submits one in-place dig: " + (error || "accepted"), async () => {
  const dir = await mkdtemp(path.join(os.tmpdir(), "mc-single-cut-"));
  const target = [0,69,0], calls = [];
  const api = { async request(url, {body}) {
    calls.push({url,body});
    return error ? {ok:false,error:{code:error,message:"server rejected target"}} : {ok:true,result:{dug:"stone"}};
  }};
  const bridge = new NativeBridge({api, executable:process.env.NATIVE_TEST_EXE,stateFile:path.join(dir,"state.json")});
  try {
    const job = bridge.run("mine_vein",{spectatorOperation:"dig",dimension:"overworld",target,block:"stone"});
    if (error) await assert.rejects(job.promise,{code:error});
    else assert.equal((await job.promise).result.mined,1);
    assert.deepEqual(calls,[{url:"/dig",body:{pos:target,collect:false,in_place:true}}]);
  } finally { bridge.close();await rm(dir,{recursive:true,force:true}); }
});

test("spectator placement uses the selected cell and one placement request", async () => {
  const { spectatorOrder } = await import("../src/native/operator-control.js");
  const dir = await mkdtemp(path.join(os.tmpdir(), "mc-place-"));
  const status = {username:"Alch", dimension:"overworld", alive:true, ready:true, pos:[0,64,0]};
  const target = [1,64,0], placements = [];
  const api = {async request(url, {body}) {
    if (url === "/status") return {result:status};
    if (url === "/inventory") return {result:{items:[{name:"cobbled_deepslate",count:2}]}};
    if (url === "/place") { placements.push(body); return {result:{placed:body.item,pos:body.pos}}; }
    throw new Error("unexpected " + url);
  }};
  const bridge = new NativeBridge({api, executable:process.env.NATIVE_TEST_EXE, stateFile:path.join(dir,"state.json")});
  try {
    for (const item of [undefined, "torch"]) {
      const {plan} = spectatorOrder({operation:"place",target,dimension:"overworld",item},status);
      const [action] = plan.tasks[0].actions;
      await bridge.run(action.type,action.params).promise;
      await assert.rejects(bridge.run(action.type,{...action.params,dimension:"the_nether"}).promise,{code:"dimension_mismatch"});
    }
    assert.deepEqual(placements,[{pos:target,item:"cobbled_deepslate"},{pos:target,item:"torch"}]);
  } finally { bridge.close(); await rm(dir,{recursive:true,force:true}); }
});

for (const reached of [true,false]) test("spectator walk beside a temporary table verifies its landing: " + reached, async () => {
  const dir=await mkdtemp(path.join(os.tmpdir(),"mc-walk-table-"));
  const stateFile=path.join(dir,"state.json"), target=[3,64,0], origin=[.5,64,.5];
  await writeFile(stateFile,JSON.stringify({temporaryWorkbench:{dimension:"overworld",pos:[0,64,1]}}));
  const probes=[],moves=[];
  const api={async request(url,{body}){
    if(url==="/status")return {result:{username:"Alch",alive:true,ready:true,dimension:"overworld",pos:origin}};
    if(url==="/get_block"){probes.push(body.pos);return {result:{name:body.pos[1]===63?"stone":"air"}};}
    if(url==="/move_to"){moves.push(body);return {result:{pos:reached?[3.5,64,.5]:origin}};}
    throw new Error("unexpected "+url);
  }};
  const bridge=new NativeBridge({api,stateFile,executable:process.env.NATIVE_TEST_EXE});
  try {
    const job=bridge.run("move_to",{spectatorOperation:"walk",dimension:"overworld",target});
    if(reached) assert.equal((await job.promise).result.reached,true);
    else {
      const code=await job.promise.then(out=>out.result.code,error=>error.code);
      assert.equal(code,"navigation_failed");
    }
    assert.deepEqual(moves,[{x:3.5,y:64,z:.5,range:0}]);
    assert.deepEqual(probes.sort(),[[3,63,0],[3,64,0],[3,65,0]]);
  } finally {bridge.close();await rm(dir,{recursive:true,force:true});}
});

for (const scenario of [
  { label: "portal interior", y: 64 },
  { label: "upper portal cell", y: 66 },
  { label: "distant upper portal cell", y: 66, x: 32 },
  { label: "solid at head height", y: 64, head: "obsidian", rejected: true },
  { label: "unsupported portal", y: 64, floor: "air", rejected: true },
  { label: "air above portal", y: 67, rejected: true }
]) test("spectator walk to " + scenario.label, async () => {
  const dir = await mkdtemp(path.join(os.tmpdir(), "mc-walk-portal-"));
  const x = scenario.x ?? 3;
  let pos = [.5, 64, .5];
  const moves = [];
  const api = { async request(url, {body}) {
    if (url === "/status") return {result: {username:"Alch", alive:true, ready:true, dimension:"overworld", pos}};
    if (url === "/get_block") {
      const [bx, y, bz] = body.pos;
      let name = y < 64 ? "stone" : "air";
      if (bx === x && bz === 0) {
        if (y === 63) name = scenario.floor ?? "obsidian";
        if (y >= 64 && y <= 66) name = y === 65 ? scenario.head ?? "nether_portal" : "nether_portal";
      }
      return {result: {name}};
    }
    if (url === "/move_to") {
      pos = [body.x, body.y, body.z];
      moves.push(pos);
      return {result: {pos}};
    }
    throw new Error("unexpected " + url);
  }};
  const bridge = new NativeBridge({api, stateFile:path.join(dir, "state.json"), executable:process.env.NATIVE_TEST_EXE});
  try {
    const outcome = await bridge.run("move_to", {spectatorOperation:"walk", dimension:"overworld", target:[x,scenario.y,0]}).promise;
    if (scenario.rejected) {
      assert.equal(outcome.result.code, "unsafe_navigation");
      assert.deepEqual(moves, []);
    } else {
      assert.deepEqual(outcome.result, {reached:true, pos:[x,64,0]});
      assert.deepEqual(moves.at(-1), [x+.5,64,.5]);
      assert.ok(x < 10 || moves.length > 1);
      assert.ok(!Object.hasOwn(outcome.state.traversedCells ?? {}, "overworld:" + JSON.stringify([x,64,0])));
      assert.deepEqual(Object.keys(outcome.state.routes ?? {}), []);
    }
  } finally { bridge.close(); await rm(dir, {recursive:true,force:true}); }
});

test("mine_vein probes six faces and clears a connected same-type vein after reaching its target", async () => {
  const dir = await mkdtemp(path.join(os.tmpdir(), "mc-ore-vein-"));
  const stateFile = path.join(dir, "state.json");
  const dug = new Set();
  const ores = new Map([["1,64,0", "iron_ore"], ["2,64,0", "iron_ore"], ["0,64,0", "copper_ore"]]);
  const getBlockCalls = new Set();
  const api = { async request(url, { body = {} } = {}) {
    if (url === "/status") return { ok: true, result: { alive: true, ready: true, health: 20, pos: [.5, 64, .5], dimension: "overworld", on_ground: true, held: { name: "iron_pickaxe", count: 1, slot: 36 } } };
    if (url === "/inventory") return { ok: true, result: { items: [{ name: "iron_pickaxe", count: 1, slot: 36 }, { name: "raw_iron", count: dug.size }], empty_slots: 30 } };
    if (url === "/find_blocks") return { ok: true, result: { blocks: dug.has("1,64,0") ? [] : [{ name: "iron_ore", pos: [1, 64, 0] }] } };
    if (url === "/get_block") {
      const key = body.pos.join(","); getBlockCalls.add(key);
      return { ok: true, result: { name: dug.has(key) ? "air" : ores.get(key) || (body.pos[1] < 64 ? "stone" : "air"), diggable: true } };
    }
    if (url === "/dig") { dug.add(body.pos.join(",")); return { ok: true, result: {} }; }
    throw new Error(`unexpected ${url}`);
  } };
  const bridge = new NativeBridge({ api, stateFile, executable: process.env.NATIVE_TEST_EXE });
  try {
    const outcome = await bridge.run("mine_vein", { types: ["iron_ore"], targetCount: 1, exploreSteps: 0 }).promise;
    assert.equal(outcome.result.currentCount, 2);
    assert.deepEqual([...dug].sort(), ["1,64,0", "2,64,0"]);
    for (const neighbor of ["2,64,0", "0,64,0", "1,65,0", "1,63,0", "1,64,1", "1,64,-1"]) assert.ok(getBlockCalls.has(neighbor), `missing six-face probe ${neighbor}`);
    assert.ok(!dug.has("0,64,0"), "the adjacent different ore is observed without bypassing the requested type filter");
  } finally { bridge.close(); await rm(dir, { recursive: true, force: true }); }
});
