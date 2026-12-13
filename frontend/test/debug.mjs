// Use a dedicated launcher. Only sessions started here may be reset or stopped.
import assert from 'node:assert/strict'
import { encode, decode } from '@msgpack/msgpack'
import { setTimeout as delay } from 'node:timers/promises'

const base = process.env.EMU_URL || 'http://127.0.0.1:8796'
const models = (await (await fetch(base+'/api/models')).json()).models
async function until(test) {
  for (let i=0;i<400;i++) {
    if (test()) return
    await delay(10)
  }
  throw Error('Timeout: '+test)
}
function connect(id) {
  const ws = new WebSocket(base.replace(/^http/,'ws')+'/ws?id='+id)
  const client = {ws, replies:[], send:(...args)=>ws.send(encode(args))}
  ws.binaryType='arraybuffer'
  ws.onmessage = e=>{
    const msg=decode(e.data)
    if(msg[0]==='debug') client.replies.push(msg)
    if(msg[0]==='frame') client.frame=msg
  }
  let seq=0
  client.debug=async (...op)=>{
    const n=++seq
    client.send('debug',n,...op)
    await until(()=>client.replies.length)
    const [,rid,error,paused,arch,rows,data]=client.replies.shift()
    assert.equal(rid,n)
    return {error,paused,arch,data,regs:Object.fromEntries(rows.map(([k,v])=>[k,v]))}
  }
  return client
}
// A CALL followed by a one-instruction loop keeps the CPU busy without
// firmware overwriting the cells between the write and the independent read.
async function checkTiEditors(a,b,tool,caps) {
  assert.equal(caps.liveMemory,true)
  const read=async(s,addr)=>(await tool('memory',s,addr,1)).data[0]
  const write=async(s,addr,v,paused)=>{
    const r=await a.debug('tool','poke',s,addr,v)
    assert.equal(r.error,'',s)
    assert.equal(r.paused,paused)
    const check=await b.debug('tool','memory',s,addr,1)
    assert.equal(check.paused,paused)
    assert.equal(check.data.data[0],v,s)
  }
  const pause=async value=>{
    a.send('pause',value)
    await until(()=>a.frame[2]===value&&b.frame[2]===value)
  }
  const reset=a.frame[6]
  a.send('reset')
  await until(()=>a.frame[6]!==reset)
  const saved=(await tool('memory','Rom',0x200,6)).data
  const program=[1,0x91,1,0xf1,2,0xf1]
  for(const [i,v] of program.entries())await write('Rom',0x200+i,v,true)
  const code=async()=>(await tool('code',0x101,false,1)).rows[0][1]
  assert.equal(await code(),'F101')
  for(const paused of [true,false]){
    for(const [space,addr] of [['Registers',8],['Registers',9],['WRAM',0x180],['WRAM',0x1ff]]){
      assert.equal((await a.debug('write','PC',0x100)).error,'')
      assert.equal((await a.debug('step')).regs.PC,0x101)
      if(!paused)await pause(false)
      assert.ok((await tool('watch')).stack.length)
      await write(space,addr,await read(space,addr),paused)
      assert.equal((await tool('watch')).stack.length,0)
      if(!paused)await pause(true)
    }
    if(!paused)await pause(false)
    const start=await tool('watch')
    for(const [space,addr,bits] of [['Registers',5,4],['WRAM',0x4ff,4],['DRAM',0x1fff,8]]){
      const old=await read(space,addr)
      await write(space,addr,old^((1<<bits)-1),paused)
      assert.notEqual((await a.debug('tool','poke',space,addr,1<<bits)).error,'')
      await write(space,addr,old,paused)
    }
    await write('Rom',0x202,2,paused)
    assert.equal(await code(),'F102')
    const end=await tool('watch')
    assert.equal(end.pc,paused?0x101:0x102)
    assert.equal(end.instructions>start.instructions,!paused)
    await write('Rom',0x202,1,paused)
    assert.equal(await code(),'F101')
    if(!paused)await pause(true)
  }
  for(const [i,v] of saved.entries())await write('Rom',0x200+i,v,true)
  a.send('reset')
}
async function check(model) {
  const url=base+'/api/instances/'+model.id
  assert.equal(model.state,'off')
  assert.equal((await fetch(url,{method:'POST'})).status,204)
  const a=connect(model.id), b=connect(model.id)
  try {
    await until(()=>a.frame && b.frame)
    assert.equal((await a.debug('step')).error,'running')
    assert.equal((await a.debug('write','PC',0)).error,'running')
    a.send('pause',true)
    await until(()=>a.frame[2] && b.frame[2])
    const state=await a.debug('read')
    assert.equal(state.error,'')
    assert.equal(b.replies.length,0)
    const key=state.arch==='ePS'?'ACC':'R0'
    const initial=state.regs[key]
    assert.ok(Number.isInteger(initial))
    const next=initial^1
    const write=await a.debug('write',key,next)
    assert.equal(write.error,'')
    assert.equal(write.regs[key],next)
    assert.equal((await b.debug('read')).regs[key],next)
    assert.equal((await b.debug('write',key,256)).error,'invalid')
    assert.equal((await b.debug('write','unknown',1)).error,'invalid')
    assert.equal((await a.debug('read')).regs[key],next)
    assert.equal((await a.debug('write',key,initial)).regs[key],initial)
    if (state.arch.startsWith('nX')) assert.equal((await a.debug('write','PC',3)).error,'invalid')
    const reset=a.frame[6]
    a.send('reset')
    await until(()=>a.frame[6]!==reset)
    const pcs=[]
    for(let i=0;i<5;i++) {
      const result=await a.debug('step')
      assert.equal(result.error,'')
      assert.equal(result.paused,true)
      pcs.push(result.regs.PC)
    }
    assert.ok(new Set(pcs).size>1,'PC did not progress')
    await delay(50)
    assert.equal((await b.debug('read')).regs.PC,pcs.at(-1))
    if(process.env.DEBUG_TOOLS!=='0') {
      const tool=async(...args)=>{
        const r=await a.debug('tool',...args)
        assert.equal(r.error,'',JSON.stringify(args))
        return r.data
      }
      const caps=await tool('caps')
      // Re-run the reset sequence without stepping and stop on a known instruction.
      const destination=(await tool('watch')).pc
      a.send('reset')
      await tool('exec',destination,false,true,0)
      const before=a.frame[7]
      a.send('pause',false)
      await until(()=>a.frame[7]>before && a.frame[2])
      assert.equal((await tool('watch')).reason,'execution')
      assert.equal((await tool('watch')).pc,destination)
      await tool('exec',destination,true)
      if(model.folder==='fx-991CN X_emu'){
        // This ROM reads F042 during startup. A frozen read is observable in R0.
        const addr=0xf042
        await tool('break',addr,false,false,true,true,false,0,255,0)
        await tool('lock',addr,'freeze',23)
        a.send('reset')
        a.send('pause',false)
        await delay(120)
        assert.equal((await tool('watch')).reason,'memory')
        assert.equal((await b.debug('read')).regs.R0,23)
        const hit=(await tool('hits',addr,false))[0]
        assert.ok(hit.registers)
        const site=await tool('code',hit.pc,true)
        assert.match(site.rows.find(r=>r[0]===hit.pc)[2],/F042/)
        await tool('lock',addr,'delete')
        await tool('clear')
        await tool('break',addr,false,false,true,false,false,0,255,0)
        a.send('reset')
        a.send('pause',false)
        await delay(100)
        assert.equal((await b.debug('read')).paused,false)
        assert.ok((await tool('hits',addr,false)).length)
        a.send('pause',true)
        await until(()=>a.frame[2])
        await tool('break',addr,false,true)
        a.send('reset')
        await a.debug('step')
      }
      if(caps.advanced) {
        a.send('reset')
        await a.debug('read')
        const revision=a.frame[7]
        await tool('run','to',destination)
        await until(()=>a.frame[2] && a.frame[7]>revision)
        assert.equal((await tool('watch')).pc,destination)
      }
      const watch=await tool('watch')
      const page=await tool('code',watch.pc,true)
      assert.ok(page.rows.some(r=>r[0]===watch.pc),'PC '+watch.pc+' absent')
      assert.ok(page.total>100)
      const [addr,bytes,ins]=page.rows[0]
      assert.equal(await tool('find',page.index,bytes,true),addr)
      assert.ok(ins)
      await tool('exec',addr,false,true,0)
      assert.equal((await tool('points')).exec[0][0],addr)
      await tool('exec',addr,true)
      if(caps.labels)assert.ok((await tool('labels')).length)
      for(const [name,base,size] of caps.spaces){
        const result=await tool('memory',name,base,16)
        assert.equal(result.data.length,Math.min(16,size))
        assert.equal((await tool('memory',name,base+size-1,2)).data.length,1)
      }
      const [space,base]=caps.spaces.find(s=>s[0]==='Ram'||s[0]==='WRAM')
      const test=base+256
      const read=async()=>(await tool('memory',space,test,1)).data[0]
      const saved=await read()
      await tool('poke',space,test,saved^1)
      assert.equal(await read(),saved^1)
      await tool('poke',space,test,saved)
      await tool('break',test,true,false,true,false,false,0,255,0)
      assert.equal((await tool('points')).memory[0][0],test)
      assert.equal((await tool('hits',test,true)).length,0)
      await tool('break',test,true,true)
      if(caps.locks){
        await tool('lock',test,'track')
        assert.equal((await tool('lock',test,'freeze',3))[0][2],true)
        await tool('lock',test,'delete')
        await tool('compare',2,31)
        a.send('pause',false)
        await until(()=>a.frame[7]>0 && a.frame[2])
        await delay(100)
        assert.equal((await tool('watch')).reason,'register')
        await tool('compare',0,0)
      }
      if(caps.trace){
        await tool('record',true,256,true)
        await a.debug('step')
        assert.ok((await tool('trace',0)).total)
        await tool('record',false,256,true)
      }
      if(state.arch==='T4x')await checkTiEditors(a,b,tool,caps)
      await tool('run','over',0)
      await delay(100)
      if(!a.frame[2]){a.send('pause',true);await until(()=>a.frame[2])}
    }
    b.send('pause',false)
    await until(()=>!a.frame[2] && !b.frame[2])
    assert.equal((await a.debug('read')).paused,false)
    console.log('PASS',model.folder,state.arch,pcs.map(v=>v.toString(16)).join(' '))
  } finally {
    a.ws.close()
    b.ws.close()
    await fetch(url,{method:'DELETE'})
  }
}
const names=process.argv.slice(2)
const selected=names.length ? names.map(name=>models.find(m=>m.folder===name)) :
  [...new Set(models.map(m=>m.hardware))].map(hardware=>{
    const candidates=models.filter(m=>m.hardware===hardware && m.state==='off')
    return candidates.find(m=>!m.folder.startsWith('svg-test-')) ?? candidates[0]
  })
assert.ok(selected.length,'No models')
for (const [i,m] of selected.entries()) {
  assert.ok(m,names[i] || 'No idle model for hardware family')
  try { await check(m) }
  catch(e) { console.error('FAIL',m.folder,e.message,e.stack.split('\n')[1]); process.exitCode=1 }
}
