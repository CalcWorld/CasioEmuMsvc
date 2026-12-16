import assert from 'node:assert/strict'
import {setTimeout as delay} from 'node:timers/promises'
import {base,models,connect,until} from './debug-client.mjs'
assert.ok(process.env.EMU_URL,'Set EMU_URL to a disposable test service')

async function check(m){
  const url=base+'/api/instances/'+m.id
  assert.equal(m.state,'off')
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id})).status,204)
  const a=connect(m.id)
  const tool=async(...args)=>{
    const r=await a.debug('tool',...args)
    assert.equal(r.error,'',JSON.stringify(args))
    return r.data
  }
  try{
    await until(()=>a.frame)
    a.send('pause',true)
    await until(()=>a.frame[2])
    const caps=await tool('caps')
    const arch=(await a.debug('read')).arch
    assert.equal(caps.calls,true)
    assert.equal(caps.bitmap,arch!=='T4x')
    if(caps.bitmap){
      const start=caps.spaces.find(s=>s[0]==='Ram')[1]
      assert.deepEqual(await tool('bitmap',start,24),(await tool('memory','Ram',start,24)).data)
      assert.equal((await tool('bitmap',0xfffff,2))[1],(await tool('bitmap',0,1))[0])
    }
    if(caps.variables){
      const vars=await tool('variables')
      assert.ok(vars.rows.length)
      for(const [,real] of vars.rows.slice(0,2)){
        const bytes=await tool('bitmap',real[0],real[2].length/2)
        assert.equal(Buffer.from(bytes).toString('hex'),real[2].toLowerCase())
      }
      if(m.hardware===5)assert.equal(vars.rows.at(-1)[0],'Theta')
      const at=({3:0x80f9,4:0xd111,5:0x91a1})[m.hardware]
      const old=(await tool('bitmap',at,1))[0]
      try{
        await tool('poke','Ram',at,0xc4)
        const complex=await tool('variables')
        assert.ok(complex.complex && !complex.rows.some(r=>r[0]==='PreAns'))
      }finally{await tool('poke','Ram',at,old)}
    }
    if(caps.files){
      assert.equal((await tool('files',0,0)).at,0x40060)
      assert.ok((await a.debug('tool','files',0x47fff,1)).error)
    }
    if(arch==='T4x'){
      const original=(await tool('memory','Rom',0x200,4)).data
      for(const [i,v] of [1,0x91,1,0xf1].entries())await tool('poke','Rom',0x200+i,v)
      assert.equal((await a.debug('write','PC',0x100)).error,'')
      await tool('callControl','start',0x101,0x101)
      assert.equal((await a.debug('step')).regs.PC,0x101)
      for(const [i,v] of original.entries())await tool('poke','Rom',0x200+i,v)
    }else{
      await tool('callControl','start',null,null)
      a.send('reset')
      a.send('pause',false)
      await delay(300)
      a.send('pause',true)
      await until(()=>a.frame[2])
    }
    await tool('callControl','stop')
    const list=await tool('calls',null,0)
    console.log(m.folder,arch,list.total,list.rows[0])
    assert.ok(!list.active && list.total)
    const [pc,count]=list.rows[0]
    const calls=await tool('calls',pc,0)
    assert.equal(calls.count,count)
    if(arch==='T4x'){
      assert.equal(pc,0x101)
      assert.equal(calls.rows[0][0],0x101)
    }
    assert.equal(typeof await tool('callStack',list.epoch,pc,0),'string')
    await tool('callControl','clear')
    assert.equal((await tool('calls',null,0)).total,0)
    assert.ok((await a.debug('tool','callStack',list.epoch,pc,0)).error)
  }finally{
    a.ws.close()
    await fetch(url,{method:'DELETE'})
  }
}
for(const m of models){
  try{await check(m)}
  catch(e){console.error('FAIL',m.folder,e.message,e.stack.split('\n')[1]);process.exitCode=1}
}
