// Run against an idle service with two stopped models. The first must have a
// blinking cursor on startup (e.g. fx-991CN X). Restore service preferences on exit.
import assert from 'node:assert/strict'
import {setTimeout as delay} from 'node:timers/promises'
import {base,models,connect,until} from './debug-client.mjs'
const endpoint=base+'/api/settings/lcd'
const original=await (await fetch(endpoint)).json()
const selected=process.argv.slice(2).map(folder=>models.find(m=>m.folder===folder))
assert.equal(new Set(selected.map(m=>m?.id)).size,2)
assert.ok(selected.length===2 && selected.every(m=>m?.state==='off'))
assert.deepEqual((await (await fetch(base+'/api/instances')).json()).instances,[])
const clients=[]
async function launch({id}) {
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:id})).status,204)
  const c=connect(id)
  clients.push({id,c})
  await until(()=>c.frame)
  return c
}
async function apply(settings) {
  const seq=clients.map(({c})=>c.frame[1])
  const response=await fetch(endpoint,{method:'PUT',body:JSON.stringify(settings)})
  assert.equal(response.status,204)
  await until(()=>clients.every(({c},i)=>c.frame[1]>seq[i]))
}
try {
  await apply({fps:15,ghosting:false})
  const first=await launch(selected[0])
  await delay(1500)
  async function sample() {
    const start=first.frame[1]
    await delay(1800)
    return first.frame[1]-start
  }
  const direct=await sample()
  const second=await launch(selected[1])
  second.send('pause',true)
  await until(()=>second.frame[2])
  await apply({fps:15,ghosting:true})
  const slow=await sample()
  await apply({fps:144,ghosting:true})
  const fast=await sample()
  await apply({fps:144,ghosting:false})
  await delay(150)
  const instant=await sample()
  console.log('LCD frames per 1.8 s',{direct,slow,fast,instant})
  assert.ok(slow<=30 && fast>slow && direct<slow && instant<slow)
  assert.equal(second.frame[2],true)
  second.send('pause',false)
  await until(()=>!second.frame[2])
  console.log('PASS live LCD settings, paused worker, new worker and sampling rate')
} finally {
  for(const {id,c} of clients){
    c.ws.close()
    await fetch(base+'/api/instances/'+id,{method:'DELETE'})
  }
  clients.length=0
  await apply(original)
}
