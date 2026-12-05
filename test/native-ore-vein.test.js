import test from "node:test";
import assert from "node:assert/strict";
import { mkdtemp, rm } from "node:fs/promises";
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
      assert.equal(moves.length, gap ? 1 : 0);
      if (gap) assert.notDeepEqual(pos.map(Math.floor), [0, 64, 0]);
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

for (const roof of ["air", "gravel"]) test("spectator dirt click with " + roof + " overhead never opens an access tunnel", async () => {
  const dir = await mkdtemp(path.join(os.tmpdir(), "mc-single-cut-"));
  const target = [0,78,-1], cuts = [], reads = [];
  const api = { async request(url, {body = {}}) {
    if (url === "/status") return {result:{username:"Alch",ready:true,alive:true,dimension:"overworld",pos:[.5,76,-.6],on_ground:true}};
    if (url === "/get_block") {
      reads.push(body.pos);
      const [x,y,z]=body.pos;
      const name = x===0 && z===-1 && y===79 ? roof : x===0 && z===-1 && y===78 && cuts.length ? "air" : "dirt";
      return {result:{name,diggable:true}};
    }
    if (url === "/dig") { cuts.push(body.pos); return {result:{dug:"dirt"}}; }
    throw new Error("unexpected " + url);
  }};
  const bridge = new NativeBridge({api, executable:process.env.NATIVE_TEST_EXE,stateFile:path.join(dir,"state.json")});
  try {
    const job = bridge.run("mine_vein",{spectatorOperation:"dig",dimension:"overworld",target,block:"dirt"});
    if (roof==="air") assert.equal((await job.promise).result.mined,1);
    else {
      const code = await job.promise.then(out=>out.result.code,error=>error.code);
      assert.equal(code,"falling_block_risk");
    }
    assert.deepEqual(cuts,roof==="air" ? [target] : []);
    assert.equal(reads.length,roof==="air" ? 7 : 6);
  } finally { bridge.close();await rm(dir,{recursive:true,force:true}); }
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
