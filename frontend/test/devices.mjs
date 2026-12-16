// Run on disposable copies. This test resets CPUs, reloads ROM and writes snapshots.
import assert from 'node:assert/strict'
import {base,models,connect,until} from './debug-client.mjs'
import {setTimeout as delay} from 'node:timers/promises'
assert.ok(process.env.EMU_URL,'Set EMU_URL to an isolated service')
async function run(m){
  assert.equal(m.state,'off')
  const url=base+'/api/instances/'+m.id
  let a
  async function start(){
    assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id})).status,204)
    a=connect(m.id)
    await until(()=>a.frame)
    a.send('pause',true)
    await until(()=>a.frame[2])
  }
  async function close(){
    a.ws.close()
    await fetch(url,{method:'DELETE'})
    for(let i=0;i<100;i++){
      const state=(await(await fetch(base+'/api/local/models')).json()).models.find(x=>x.id===m.id).state
      if(state==='off')return
      await delay(25)
    }
    throw Error('Worker did not exit')
  }
  const tool=async(...op)=>{
    const r=await a.debug('tool',...op)
    assert.equal(r.error,'',op[0])
    return r.data
  }
  await start()
  try{
    const caps=await tool('caps'),hw=await tool('hardware')
    assert.ok(caps.hardware && caps.snapshots && hw.cps)
    if(caps.qr)assert.ok(Array.isArray((await tool('qr')).history))
    // QR capture is narrower than nX hardware controls (e.g. MathPrint and Solar II).
    assert.equal(hw.threshold!==undefined,!caps.advanced)
    if(hw.threshold!==undefined){
      for(const [k,v] of [['threshold',18],['buffer',1],['brightness',225],['pd',85]])
        assert.equal((await tool('configure',k,v))[k],k==='brightness'?2.25:v)
      await tool('configure','irq',5)
      assert.ok((await a.debug('tool','configure','irq',64)).error)
    }else assert.ok((await a.debug('tool','configure','pd',3)).error)
    assert.equal((await tool('configure','cps',18)).cps,262144)
    assert.ok((await a.debug('tool','configure','cps',29)).error)
    const initial=await tool('snapshots')
    const state=await a.debug('read'),key=state.arch==='ePS'?'ACC':'R0'
    const [space,baseAddr]=caps.spaces.find(([s])=>s==='Ram'||s==='WRAM')
    const address=state.arch==='ePS'?256:baseAddr+16
    const read=async()=>(await tool('memory',space,address,1)).data[0]
    const old=await read()
    const root=await tool('snapshotSave',0,'Test α')
    const pic=await tool('snapshotPreview',root)
    assert.equal(pic.length,a.frame[3].length+a.frame[4].length+4)
    const child=await tool('snapshotSave',root,'child')
    const leaf=await tool('snapshotSave',child,'leaf')
    await tool('poke',space,address,old^1)
    assert.equal(await read(),old^1)
    assert.equal((await a.debug('write',key,state.regs[key]^1)).error,'')
    await tool('snapshotLoad',root)
    assert.equal(await read(),old)
    assert.equal((await a.debug('read')).regs[key],state.regs[key])
    assert.ok(a.frame[2])
    await close()
    await start()
    assert.equal((await tool('snapshots')).find(n=>n[0]===leaf)[1],child)
    async function archive(id,tree){
      const size=await tool('snapshotExport',id,tree)
      const bytes=new Uint8Array(size)
      for(let i=0;i<size;i+=262144)bytes.set(await tool('snapshotRead',i),i)
      return bytes
    }
    const file=await archive(child,true)
    assert.equal(new DataView((await archive(child,false)).buffer).getUint32(8,true),1)
    assert.equal(new DataView((await archive(0,true)).buffer).getUint32(8,true),initial.length+3)
    for(let i=0;i<file.length;i+=8192)await tool('snapshotChunk',i,file.subarray(i,i+8192))
    await tool('snapshotImport',file.length)
    const list=await tool('snapshots')
    assert.equal(list.at(-2)[1],0)
    assert.equal(list.at(-1)[1],list.at(-2)[0])
    await tool('snapshotLoad',list.at(-1)[0])
    await tool('snapshotDelete',list.at(-2)[0])
    await tool('snapshotDelete',root)
    assert.deepEqual(await tool('snapshots'),initial)
    await tool('snapshotChunk',0,file.slice(0,20))
    assert.ok((await a.debug('tool','snapshotImport',20)).error)
    assert.deepEqual(await tool('snapshots'),initial)
    let originalCode
    if(state.arch==='T4x'){
      originalCode=(await tool('code',0x100,false,1)).rows[0][1]
      const byte=(await tool('memory','Rom',0x200,1)).data[0]
      await tool('poke','Rom',0x200,byte^1)
      assert.notEqual((await tool('code',0x100,false,1)).rows[0][1],originalCode)
    }
    const before=a.frame[6]
    await tool('reload')
    await until(()=>a.frame[6]!==before)
    assert.equal(a.frame[2],true)
    if(originalCode)assert.equal((await tool('code',0x100,false,1)).rows[0][1],originalCode)
    console.log('PASS',m.folder,state.arch,file.length)
  }finally{await close()}
}
for(const m of models)if(process.argv.length===2 || process.argv.slice(2).includes(m.folder)){
  try{await run(m)}catch(e){console.error('FAIL',m.folder,e.message.slice(0,200),e.stack.split('\n').find(l=>l.includes('devices.mjs')));process.exitCode=1}
}
