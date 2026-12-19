// Inspect the wire, not the decoded browser API. Run with an idle local model.
import assert from 'node:assert/strict'
import {request} from 'node:http'
import {randomBytes} from 'node:crypto'
import {constants,inflateRawSync,deflateRawSync} from 'node:zlib'
import {encode,decode} from '@msgpack/msgpack'

const base=process.env.EMU_URL||'http://127.0.0.1:8796'
const threshold=1024
const {models}=await (await fetch(base+'/api/local/models')).json()
const model=models.find(m=>m.folder===(process.argv[2]||'fx-991CN X_emu'))
assert.equal(model?.state,'off','Select an idle model')

async function inspect(offer) {
  const headers={Connection:'Upgrade',Upgrade:'websocket','Sec-WebSocket-Version':'13',
    'Sec-WebSocket-Key':randomBytes(16).toString('base64')}
  if(offer) headers['Sec-WebSocket-Extensions']='permessage-deflate; client_max_window_bits'
  const [res,socket,head]=await new Promise((resolve,reject)=>{
    const req=request(base+'/ws?id='+model.id,{headers})
    req.on('upgrade',(...args)=>resolve(args)).on('error',reject)
    req.on('response',r=>{r.resume();reject(Error('HTTP '+r.statusCode))})
    req.setTimeout(5000,()=>req.destroy(Error('upgrade timeout')))
    req.end()
  })
  try {
    const ext=res.headers['sec-websocket-extensions']||''
    assert.equal(ext.includes('permessage-deflate'),offer)
    if(offer) assert.match(ext,/server_no_context_takeover/)
    let pending=head
    const seen=new Set()
    const timer=setTimeout(()=>socket.destroy(Error('Missing messages')),5000)
    timer.unref()
    // Exercise compressed client input as well as uncompressed fallback.
    const raw=encode(['debug',42,'read'])
    const data=offer?deflateRawSync(raw,{finishFlush:constants.Z_SYNC_FLUSH}).subarray(0,-4):raw
    const mask=randomBytes(4)
    const masked=Buffer.from(data).map((b,i)=>b^mask[i%4])
    socket.write(Buffer.concat([Buffer.from([offer?0xc2:0x82,128+data.length]),mask,masked]))
    for await(const chunk of socket) {
      pending=Buffer.concat([pending,chunk])
      while(pending.length>=2) {
        const n=pending[1]&127, offset=n===127?10:n===126?4:2
        if(pending.length<offset) break
        const size=n===127?Number(pending.readBigUInt64BE(2)):n===126?pending.readUInt16BE(2):n
        if(pending.length<offset+size) break
        assert.equal(pending[0]&0x8f,0x82)
        const compressed=Boolean(pending[0]&64)
        const body=pending.subarray(offset,offset+size)
        pending=pending.subarray(offset+size)
        const bytes=compressed?inflateRawSync(Buffer.concat([body,Buffer.from([0,0,255,255])]),
          {finishFlush:constants.Z_SYNC_FLUSH}):body
        const msg=decode(bytes)
        assert.equal(compressed,offer&&bytes.length>=threshold,msg[0])
        if(msg[0]==='debug') assert.deepEqual(msg.slice(1,3),[42,''])
        if(!seen.has(msg[0])) console.log(model.folder,msg[0],bytes.length,'->',size,'RSV1',compressed)
        seen.add(msg[0])
        if(['model','frame','debug'].every(k=>seen.has(k))) {
          clearTimeout(timer)
          return
        }
      }
    }
    assert.fail('unexpected EOF')
  } finally {socket.destroy()}
}
assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
try {
  await inspect(true)
  await inspect(false)
} finally {
  assert.ok((await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})).ok)
}
