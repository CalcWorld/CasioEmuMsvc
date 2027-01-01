// node frontend/test/wasm-core.mjs <core.js> <model directory> [...]
import assert from 'node:assert/strict'
import { createRequire } from 'node:module'
import { readdirSync, readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { encode, decode } from '@msgpack/msgpack'

const [modulePath,...models]=process.argv.slice(2)
assert(models.length,'Expected CasioEmuCore.js and at least one model directory')
const core=await createRequire(import.meta.url)(resolve(modulePath))()
const {FS}=core
function copy(from,to){
  FS.mkdir(to)
  for(const file of readdirSync(from,{withFileTypes:true})){
    const path=resolve(from,file.name)
    if(file.isDirectory())copy(path,to+'/'+file.name)
    else if(file.isFile())FS.writeFile(to+'/'+file.name,readFileSync(path))
  }
}
function request(channel,...command){
  const result=decode(core.exchange(channel,encode(command)))
  assert(!result.error,result.error)
  return result
}
for(const [i,dir] of models.entries()){
  const path='/test-'+i
  copy(dir,path)
  const info=request(0,'inspect',path)
  assert.equal(request(0,'load',path),true)
  for(const channel of [1,2]){
    const [model,frame]=request(channel,'attach')
    assert.equal(model[2],info.name)
    assert.equal(frame[3].length,model[6]*model[7])
    request(channel,'subscribe',0,1,30,'cpu')
  }
  const pause=request(1,'pause',true)
  assert(pause.some(([op,,paused])=>op==='frame'&&paused))
  for(const batch of [pause,request(2,'poll')]){
    assert(batch.some(([op,,,,error,value])=>op==='update'&&!error&&value.paused))
  }
  const codeTool=(channel,op,...args)=>{
    const [kind,,error,,,,data]=request(channel,'debug',9,'tool',op,...args)[0]
    assert.equal(kind,'debug')
    assert.equal(error,'')
    return data
  }
  const firstPage=channel=>codeTool(channel,'code',0,false,8)
  const page=firstPage(1)
  assert.deepEqual(firstPage(2),page)
  assert.equal(codeTool(1,'releaseCode'),false)
  assert.equal(codeTool(1,'releaseCode'),false)
  assert.equal(codeTool(2,'releaseCode'),true)
  assert.deepEqual(firstPage(1),page)
  assert.deepEqual(firstPage(2),page)
  request(1,'detach')
  assert.equal(codeTool(2,'releaseCode'),true)
  const [, ,error,paused,arch,registers]=request(2,'debug',1,'read')[0]
  assert.equal(error,'')
  assert(paused && registers.length)
  const tool=(...args)=>{
    const [op,,error,,,,data]=request(2,'debug',3,'tool',...args)[0]
    assert.equal(op,'debug')
    assert.equal(error,'',args[0])
    return data
  }
  const caps=tool('caps')
  assert.equal(caps.architecture,arch)
  assert.deepEqual(caps.limits.clockExponent,[1,28])
  assert.deepEqual(caps.limits.clockHz,[1,268435456])
  assert.equal(!!caps.limits.nx,arch==='nX-U8'||arch==='nX-U16')
  assert.equal(!!caps.limits.bitmap,arch!=='T4x')
  assert.equal(!!caps.limits.traceCapacity,arch==='ePS')
  assert(caps.codeMap.length)
  for(const [space,code,memory,length,stride] of caps.codeMap){
    const [,base,size]=caps.spaces.find(s=>s[0]===space)
    assert(memory>=base&&memory+length<=base+size&&length>0)
    assert.equal(stride,caps.unit==='word'?2:1)
    assert(code>=0)
  }
  const bytes=(space,at)=>Array.from(tool('memory',space,at,2).data)
  const readCode=at=>tool('readCode','Code',at,1)[0]
  function mappedWrite(space,logical,physical){
    const old=bytes(space,physical), changed=[old[0]^0x5a,old[1]]
    assert.equal(readCode(logical),old[0]|old[1]<<8)
    assert.equal(tool('writeBlock','Code',logical,changed),2)
    assert.deepEqual(bytes(space,physical),changed)
    assert.equal(readCode(logical),changed[0]|changed[1]<<8)
    assert.equal(tool('writeBlock','Code',logical,old),2)
    assert.deepEqual(bytes(space,physical),old)
  }
  if(info.hardware===5){
    assert(caps.codeMap.some(r=>r[0]==='Rom'&&r[1]===0x70000&&r[2]===0x5e000&&r[3]===0x2000))
    assert(caps.codeMap.some(r=>r[0]==='Rom'&&r[1]===0xf0000&&r[2]===0x5e000&&r[3]===0x2000))
    mappedWrite('Rom',0x70000,0x5e000)
    assert.equal(readCode(0xf0000),readCode(0x70000))
  }
  if(info.hardware===6){
    assert(caps.codeMap.some(r=>r[0]==='Flash'&&r[1]===0x80000&&r[2]===0))
    mappedWrite('Flash',0x80000,0)
  }
  if(arch==='ePS'||arch==='T4x'){
    for(const [space,code,memory,length] of caps.codeMap){
      if(length<2)continue
      const raw=bytes(space,memory)
      assert.equal(readCode(code*2),arch==='ePS'?(raw[0]<<8)|raw[1]:raw[0]|(raw[1]<<8))
    }
  }
  console.log('PASS core-supplied debugger architecture, bounds and Code ↔ image map',info.name)
  const id=tool('snapshotSave',0,'smoke')
  assert(id>0)
  const mode=tool('hardware').factory_test
  const supported=info.hardware<9 && (info.hardware!==7 || info.real)
  assert.equal(mode!==undefined,supported)
  const ki=()=>tool('memory','All',0xf040,1).data[0]
  const matrix=supported && info.hardware!==7
  const before=matrix && ki()
  if(mode!==undefined){
    assert.equal(typeof mode,'boolean')
    assert.equal(tool('configure','factory_test',Number(!mode)).factory_test,!mode)
    if(matrix && !mode)assert.equal(ki(),0xe7)
  }else{
    assert.ok(request(2,'debug',4,'tool','configure','factory_test',1)[0][2])
  }
  assert.deepEqual(Array.from(tool('snapshotPreview',id).slice(0,4)),[76,67,68,1])
  request(2,'debug',2,'step')
  tool('snapshotLoad',id)
  assert.equal(tool('hardware').factory_test,matrix?!mode:mode)
  if(matrix){
    tool('configure','factory_test',Number(mode))
    assert.equal(ki(),before)
  }
  tool('snapshotDelete',id)
  assert(request(2,'pause',false).some(([op,,paused])=>op==='frame'&&!paused))
  request(2,'detach')
  request(0,'save')
  core._casioemu_core_shutdown()
  console.log('PASS',info.name,arch)
}
