// Use a dedicated launcher. Only sessions started here may be reset or stopped.
import assert from 'node:assert/strict'
import { encode, decode } from '@msgpack/msgpack'
import { setTimeout as delay } from 'node:timers/promises'

const base = process.env.EMU_URL || 'http://127.0.0.1:8796'
const models = (await (await fetch(base+'/api/local/models')).json()).models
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
export {base,models,connect,until}
