// Run against a native service. Open and close only the idle test instance.
import assert from 'node:assert/strict'
import {setTimeout as delay} from 'node:timers/promises'
import {base,connect,models,until} from './debug-client.mjs'

const m=models.find(m=>m.hardware===5&&m.state==='off')
assert.ok(m,'An idle ClassWiz II model is required')
const url=base+'/api/instances/'+m.id
assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id})).status,204)
const a=connect(m.id)
try {
  await until(()=>a.frame)
  a.send('pause',true)
  await until(()=>a.frame[2])
  async function tool(...args) {
    const r=await a.debug('tool',...args)
    assert.equal(r.error,'',args[0])
    return r.data
  }
  const read=async address=>(await tool('memory','All',address,1)).data[0]
  const write=(address,value)=>tool('poke','All',address,value)
  const block=await read(0xf028)
  const registers=[0xf2c0,0xf2c1,0xf2c2,0xf2c3]
  const old=[]
  for(const reg of registers)old.push(await read(reg))
  try {
    await write(0xf028,block&~16)
    await write(0xf2c0,0)
    await write(0xf2c1,2)
    await write(0xf2c0,1)
    assert.equal(await read(0xf2c0),1)
    await delay(360)
    assert.equal(await read(0xf2c0),0)
    assert.equal(await read(0xf2c1),0)
    console.log('PASS silent buzzer one-shot',m.folder)
  } finally {
    for(let i=3;i>=0;i--)await write(registers[i],old[i])
    await write(0xf028,block)
  }
} finally {
  a.ws.close()
  await fetch(url,{method:'DELETE'})
}
