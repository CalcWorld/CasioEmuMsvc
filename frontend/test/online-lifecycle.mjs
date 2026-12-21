// Run against an idle, signed-in test service. Logout is opt-in because it revokes authorization.
import assert from 'node:assert/strict'
import {get} from 'node:http'
const base=process.env.EMU_URL
assert.ok(base && process.env.ONLINE_MODEL_ID,'Set EMU_URL and ONLINE_MODEL_ID')
const headers={Origin:base,'X-CasioEmu-Local-Manager':'1'}
async function request(path,method='GET',body) {
  const response=await fetch(base+'/api/'+path,{method,headers,body})
  assert.ok(response.ok,path+' returned '+response.status)
  return response.status===204?null:response.json()
}
const instances=async()=> (await request('instances')).instances
const list=async()=> (await request('online/models')).models
const id=process.env.ONLINE_MODEL_ID
assert.deepEqual(await instances(),[])
const {models}=await request('online/refresh','POST')
assert.equal(new Set(models.map(m=>m.id)).size,models.length)
assert.equal(models.find(m=>m.id===id)?.state,'off')
const owned=new Set()
try {
  const launches=await Promise.allSettled([1,2].map(async()=>{
    const item=await request('online/launch','POST',id)
    owned.add(item.instanceId)
    return item
  }))
  for(const launch of launches) if(launch.status==='rejected') throw launch.reason
  const item=launches[0].value
  assert.equal(item.state,'running')
  assert.ok(item.instanceId && item.width && item.height)
  assert.deepEqual(launches[1].value,item)
  assert.deepEqual((await list()).filter(m=>m.id===id),[item])
  assert.deepEqual((await instances()).map(i=>i.id),[item.instanceId])
  const proxy={...headers,'X-Forwarded-For':'192.0.2.1'}
  const viaProxy=async(path,method='GET')=>fetch(base+'/api/'+path,{headers:proxy,method})
  assert.deepEqual((await (await viaProxy('instances')).json()).instances,[])
  const path='instances/'+item.instanceId
  assert.equal((await viaProxy(path+'/panel')).status,403)
  assert.equal((await viaProxy(path+'/restart','POST')).status,403)
  assert.equal((await viaProxy(path,'DELETE')).status,403)
  const handshake=headers=>new Promise((resolve,reject)=>{
    get(base+'/ws?id='+item.instanceId,{headers:{...headers,Connection:'Upgrade',Upgrade:'websocket',
      'Sec-WebSocket-Version':'13','Sec-WebSocket-Key':'dGhlIHNhbXBsZSBub25jZQ=='}},res=>{
      res.resume()
      resolve(res.statusCode)
    }).on('upgrade',(res,socket)=>{socket.destroy();resolve(res.statusCode)}).on('error',reject)
  })
  assert.equal(await handshake(proxy),404)
  assert.equal(await handshake(headers),101)
  if(process.argv.includes('--logout')) {
    const local=process.env.LOCAL_MODEL_ID
    assert.ok(local,'Set LOCAL_MODEL_ID for logout isolation check')
    await request('local/launch','POST',local)
    owned.add(local)
    await request('online/logout','POST')
    assert.equal((await request('online/status')).signedIn,false)
    assert.deepEqual(await list(),[])
    assert.deepEqual((await instances()).map(i=>i.id),[local])
  } else {
    await request('instances/'+item.instanceId,'DELETE')
    assert.equal((await list()).find(m=>m.id===id).state,'off')
  }
  console.log('PASS online concurrent launch, catalogue and lifecycle')
} finally {
  for(const instance of await instances())
    if(owned.has(instance.id)) await request('instances/'+instance.id,'DELETE')
}
