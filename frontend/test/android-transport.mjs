import assert from 'node:assert/strict'
import {setImmediate as tick} from 'node:timers/promises'
import test from 'node:test'
const source=new URL('../packages/sdk/transport.ts',import.meta.url)
let serial=0
async function environment(url='https://appassets.androidplatform.net/emu/') {
  const sent=[]
  const host={onmessage:null,postMessage(data){sent.push(data)}}
  const view={location:new URL(url),document:{},casioAndroid:host,setTimeout,clearTimeout}
  globalThis.window=view
  const module=await import(source.href+'?qa='+serial++)
  return {sent,host,module,emit:data=>host.onmessage?.({data:typeof data==='string'||data instanceof ArrayBuffer?data:JSON.stringify(data)})}
}
function fields(request){const parts=request.split(':');assert.equal(parts[0],'android-packet');assert.equal(parts.length,3);return {id:Number(parts[1]),nonce:Number(parts[2])}}
function packet(request,bytes,override={}){const f={...fields(request),...override};const header=8;const result=new Uint8Array(bytes.length+header);const view=new DataView(result.buffer);view.setUint32(0,f.id,true);view.setUint32(4,f.nonce,true);result.set(bytes,header);return result.buffer}
const unavailable=request=>({type:'android-packet-unavailable',...fields(request)})
const command=value=>JSON.parse(value)

test('exact origin, real ArrayBuffer data and fallback to MessagePack bytes',async()=>{
  const {module}=await environment('https://other.invalid/');assert.equal(module.nativeBridge(),undefined)
  const env=await environment(),{host,module:m,sent,emit}=env
  assert.equal(m.singleWindowHost(),true)
  const connection=m.openConnection('123'),received=[]
  connection.onmessage=e=>received.push([...new Uint8Array(e.data)])
  const {id,binary}=command(sent[0]);assert.equal(binary,true)
  emit({type:'opened',id});assert.equal(connection.readyState,1)
  emit({type:'packet',id,binary:true,length:3})
  const first=sent.at(-1);assert.equal(fields(first).id,id)
  emit(packet(first,[9,9,9],{id:id+100}));await tick();assert.deepEqual(received,[])
  emit(packet(first,[9,9,9],{nonce:fields(first).nonce+100}));await tick();assert.deepEqual(received,[])
  emit(packet(first,[0,128,255]));await tick();assert.deepEqual(received,[[0,128,255]])
  assert.equal(command(sent.at(-1)).type,'credit')
  emit({type:'packet',id,binary:true,length:3})
  emit(unavailable(sent.at(-1)));await tick();assert.equal(command(sent.at(-1)).type,'fallback')
  emit({type:'packet',id,payload:'AQID'});await tick();assert.deepEqual(received.at(-1),[1,2,3])
  assert.equal(command(sent.at(-1)).type,'credit')
  connection.close()
})

test('a stale delayed binary packet must never satisfy a subsequent read on the same channel',async()=>{
  const {module:m,sent,emit}=await environment(),received=[]
  const connection=m.openConnection('456');connection.onmessage=e=>received.push([...new Uint8Array(e.data)])
  const {id}=command(sent[0]);emit({type:'opened',id})
  emit({type:'packet',id,binary:true,length:3})
  const first=sent.at(-1)
  emit(unavailable(first));await tick()
  assert.equal(command(sent.at(-1)).type,'fallback')
  emit({type:'packet',id,payload:'AQID'});await tick()
  assert.deepEqual(received,[[1,2,3]])
  emit({type:'packet',id,binary:true,length:3})
  // Deliberately reorder a late binary completion of the preceding read.
  // This is a JS transport fault-injection test, not a real WebView runtime.
  const second=sent.at(-1)
  emit(packet(first,[1,2,3]));await tick()
  const staleAccepted=received.length!==1
  emit(packet(second,[4,5,6]));await tick()
  connection.close()
  assert.equal(staleAccepted,false,'same channel ID accepted a previous packet')
  assert.deepEqual(received,[[1,2,3],[4,5,6]])
})

test('truncated binary falls back, and closing suppresses late credit',async()=>{
  const {module:m,sent,emit}=await environment(),received=[]
  const connection=m.openConnection('789');connection.onmessage=e=>received.push([...new Uint8Array(e.data)])
  const {id}=command(sent[0]);emit({type:'opened',id})
  emit({type:'packet',id,binary:true,length:3});emit(packet(sent.at(-1),[1,2]));await tick()
  assert.equal(command(sent.at(-1)).type,'fallback');assert.deepEqual(received,[])
  emit({type:'packet',id,payload:'AQID'});await tick();assert.deepEqual(received,[[1,2,3]])
  emit({type:'packet',id,binary:true,length:3});const request=sent.at(-1)
  connection.close();const count=sent.length
  emit(packet(request,[4,5,6]));await tick();assert.equal(sent.length,count)
  assert.equal(command(sent.at(-1)).type,'close');assert.deepEqual(received,[[1,2,3]])
})

test('SAF export chunk bytes, order, cancellation and failure',async()=>{
  const {module:m,sent,emit}=await environment()
  const data=Uint8Array.from({length:48*1024*2+17},(_,i)=>i%251)
  const blob=new Blob([data],{type:'application/octet-stream'})
  const decode=value=>JSON.parse(value.slice('android-save:'.length))
  const pending=m.saveAndroidFile(blob,'qa.synthetic')
  const open=decode(sent.at(-1));assert.equal(open.type,'open');assert.equal(open.length,data.length)
  emit({type:'android-save-picking',id:open.id})
  let offset=0
  while(offset<data.length){
    emit({type:'android-save-ack',id:open.id})
    await tick();await tick()
    const chunk=decode(sent.at(-1));assert.equal(chunk.type,'chunk');assert.equal(chunk.offset,offset)
    const bytes=Buffer.from(chunk.payload,'base64'),length=Math.min(48*1024,data.length-offset)
    assert.equal(bytes.byteLength,length);assert.deepEqual([...bytes],[...data.subarray(offset,offset+length)])
    offset+=length
  }
  emit({type:'android-save-done',id:open.id});assert.equal(await pending,true)
  const canceled=m.saveAndroidFile(new Blob(['cancel']), 'cancel.txt')
  const next=decode(sent.at(-1));emit({type:'android-save-cancel',id:next.id});assert.equal(await canceled,false)
  const failed=m.saveAndroidFile(new Blob(['fail']), 'fail.txt')
  const failedId=decode(sent.at(-1)).id;emit({type:'android-save-failed',id:failedId});await assert.rejects(failed,/Native save failed/)
  assert.equal(decode(sent.at(-1)).type,'cancel')
})

test.after(()=>{delete globalThis.window})
