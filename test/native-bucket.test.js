import assert from "node:assert/strict";
import test from "node:test";
import { NativeBridge } from "../src/native/bridge.js";
import { mkdtemp, rm } from "node:fs/promises";
import os from "node:os";
import path from "node:path";

for (const gained of [true,false]) test("lava pickup verifies inventory: " + gained, async () => {
  const dir=await mkdtemp(path.join(os.tmpdir(),"mc-bucket-"));
  const source=[1,63,0];
  let clicked=false;
  const api={async request(url,{body}){
    if(url==="/inventory")return {result:{items:[{name:clicked && gained?"lava_bucket":"bucket",count:1}]}};
    if(url==="/status")return {result:{pos:[.5,64,.5],on_ground:true,alive:true,ready:true,dimension:"overworld"}};
    if(url==="/find_blocks")return {result:{blocks:[{pos:source}]}};
    if(url==="/get_block"){
      const [x,y,z]=body.pos;
      const name=String(body.pos)===String(source)?"lava":x===0&&y===63&&z===0?"stone":"air";
      return {result:{name,properties:{level:0}}};
    }
    if(url==="/interact"){assert.deepEqual(body,{pos:source,item:"bucket"});clicked=true;return {result:{changed:false}};}
    throw new Error("unexpected "+url);
  }};
  const bridge=new NativeBridge({api,stateFile:path.join(dir,"state.json"),executable:process.env.NATIVE_TEST_EXE});
  try{
    const {result}=await bridge.run("interact",{item:"bucket",fillFrom:"lava",pos:source}).promise;
    assert.ok(clicked);
    if(gained)assert.equal(result.filled,"lava_bucket");
    else assert.equal(result.code,"resource_unavailable");
  }finally{bridge.close();await rm(dir,{recursive:true,force:true});}
});
