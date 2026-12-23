// Run with max_instances=1 on an idle service. No online download is required.
import assert from 'node:assert/strict'
const base=process.env.EMU_URL
assert.ok(base)
const json=async path=>(await fetch(base+'/api/'+path)).json()
const {models,onlineModels}=await json('local/models')
const active=async()=>(await json('instances')).instances
assert.deepEqual(await active(),[])
const candidates=['fx-991CN X_emu','ti30xb-svg'].map(folder=>models.find(m=>m.folder===folder)).filter(Boolean)
const [a,b]=candidates.length===2?candidates:models
assert.ok(a&&b)
const launch=id=>fetch(base+'/api/local/launch',{method:'POST',body:id})
const stop=id=>fetch(base+'/api/instances/'+id,{method:'DELETE'})
const limited=async response=>{
  assert.equal(response.status,409)
  assert.deepEqual(await response.json(),{error:'instance-limit'})
}
try {
  const replies=await Promise.all([launch(a.id),launch(b.id)])
  assert.deepEqual(replies.map(r=>r.status).sort(),[204,409])
  await limited(replies.find(r=>r.status===409))
  const running=(await active())
  assert.equal(running.length,1)
  const id=running[0].id
  assert.equal((await launch(id)).status,204)
  if(onlineModels && (await json('online/status')).signedIn) {
    await limited(await fetch(base+'/api/online/launch',{method:'POST',body:'quota-probe',
      headers:{Origin:base,'X-CasioEmu-Local-Manager':'1'}}))
    console.log('PASS local worker consumes online capacity')
  }
  assert.equal((await stop(id)).status,204)
  assert.equal((await launch(id===a.id?b.id:a.id)).status,204)
  console.log('PASS concurrent limit, reuse and capacity after exit')
} finally {
  for(const item of await active()) if(item.id===a.id||item.id===b.id) await stop(item.id)
}
