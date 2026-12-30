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

test('paste needs a trusted click and accepts only its own text reply',async()=>{
  const {module:m,sent,emit}=await environment()
  await assert.rejects(m.pasteText({isTrusted:false}))
  assert.deepEqual(sent,[])
  const first=m.pasteText({isTrusted:true})
  const second=m.pasteText({isTrusted:true})
  assert.deepEqual(sent,['paste-text:1','paste-text:2'])
  emit({type:'paste-text',id:2,payload:null})
  await assert.rejects(second)
  emit({type:'paste-text',id:2,payload:'late'})
  emit({type:'paste-text',id:1,payload:'00 0F\n中文'})
  assert.equal(await first,'00 0F\n中文')
})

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

test('Android management upload streams negotiated chunks, retaining old-host fallback',async()=>{
  for(const negotiated of [true,false]){
    const {module:m,sent,emit}=await environment()
    const data=Buffer.alloc(512*1024+17)
    for(let i=0;i<data.length;i++)data[i]=i%251
    const file=new Blob([data])
    file.arrayBuffer=()=>{throw Error('must not read the whole file')}
    const request=m.request('/api/local/import',{method:'POST',body:file})
    await tick()
    const open=command(sent.at(-1))
    assert.equal(open.type,'request');assert.equal(open.length,data.length)
    assert.equal(open.largeUpload,true)
    const chunkSize=negotiated?192*1024:48*1024
    let offset=0,chunks=0
    while(offset<data.length){
      emit({type:'ack',id:open.id,...(!offset&&negotiated?{chunkSize}:{})})
      const before=sent.length
      for(let i=0;i<20&&sent.length===before;i++)await tick()
      const upload=command(sent.at(-1))
      assert.equal(upload.type,'upload')
      const payload=Buffer.from(upload.payload,'base64')
      const n=Math.min(chunkSize,data.length-offset)
      assert.equal(payload.length,n)
      assert.ok(payload.equals(data.subarray(offset,offset+n)))
      offset+=n;chunks++
    }
    assert.equal(chunks,Math.ceil(data.length/chunkSize))
    emit({type:'reply',id:open.id,status:204,length:0})
    assert.equal((await request).status,204)
  }
})
test('an aborted upload never sends a late provider chunk',async()=>{
  const {module:m,sent,emit}=await environment()
  const blob=new Blob([new Uint8Array(100)])
  let finishRead
  blob.slice=()=>({arrayBuffer:()=>new Promise(resolve=>finishRead=resolve)})
  const abort=new AbortController()
  const request=m.request('/api/local/import',{method:'POST',body:blob,signal:abort.signal})
  await tick()
  const {id}=command(sent.at(-1))
  emit({type:'ack',id,chunkSize:192*1024})
  assert.ok(finishRead)
  const rejected=assert.rejects(request)
  abort.abort()
  await rejected
  assert.equal(command(sent.at(-1)).type,'cancel')
  const before=sent.length
  finishRead(new ArrayBuffer(100));await tick()
  assert.equal(sent.length,before)
  // A provider failure after the cancellation also cannot dispatch a
  // second cancel or resurrect the request.
  let rejectRead
  blob.slice=()=>({arrayBuffer:()=>new Promise((_,reject)=>rejectRead=reject)})
  const secondAbort=new AbortController()
  const second=m.request('/api/local/import',{method:'POST',body:blob,signal:secondAbort.signal})
  await tick()
  const secondId=command(sent.at(-1)).id
  emit({type:'ack',id:secondId,chunkSize:192*1024})
  const secondRejected=assert.rejects(second)
  secondAbort.abort();await secondRejected
  const after=sent.length
  rejectRead(Error('provider canceled'));await tick()
  assert.equal(sent.length,after)
})

test('native file operations send opaque metadata, not file uploads',async()=>{
  const {module:m,sent,emit}=await environment()
  const reply=(id,status,value)=>{
    const data=value===undefined?Buffer.alloc(0):Buffer.from(JSON.stringify(value))
    emit({type:'reply',id,status,length:data.length,headers:{'Content-Type':'application/json'}})
    if(data.length){
      assert.deepEqual(command(sent.at(-1)),{type:'pull',id})
      emit({type:'chunk',id,payload:data.toString('base64')})
    }
  }
  const pick=m.nativeFileRequest('file-pick')
  const request=command(sent.at(-1)),id=request.id
  assert.deepEqual(request,{type:'file-pick',id})
  emit({type:'picking',id});emit({type:'processing',id})
  const selected={token:'opaque-fixture',name:'test.package',size:9_117_428,encrypted:true}
  reply(id,200,selected)
  assert.deepEqual(await (await pick).json(),selected)
  for(const [status,password] of [[422,'wrong'],[201,'fixture🐾']]){
    const operation=m.nativeFileRequest('file-import',{token:selected.token,password})
    const msg=command(sent.at(-1))
    assert.deepEqual(msg,{token:selected.token,password,type:'file-import',id:msg.id})
    reply(msg.id,status,status===422?{error:'password-invalid'}:undefined)
    assert.equal((await operation).status,status)
  }
  const save=m.nativeFileRequest('file-export',{model:'fixture',name:'test.package',password:'fixture🐾'})
  const msg=command(sent.at(-1))
  assert.equal(msg.type,'file-export');assert.equal(msg.model,'fixture')
  emit({type:'picking',id:msg.id});emit({type:'processing',id:msg.id})
  reply(msg.id,200,{saved:true})
  assert.deepEqual(await (await save).json(),{saved:true})
  const noPick=m.nativeFileRequest('file-pick'),cancelId=command(sent.at(-1)).id
  emit({type:'picking',id:cancelId});reply(cancelId,204)
  assert.equal((await noPick).status,204)
  const diagnostics=m.nativeFileRequest('file-export',{kind:'diagnostics'})
  const diagnosticId=command(sent.at(-1)).id
  reply(diagnosticId,200,{saved:true});assert.equal((await diagnostics).status,200)
  assert.ok(sent.every(s=>s.length<1024&&!['upload','request'].includes(command(s).type)))
})
test('disposing native picker cancels pending operations and ignores late replies',async()=>{
  const {module:m,sent,emit}=await environment(),abort=new AbortController()
  const operation=m.nativeFileRequest('file-pick',{},abort.signal)
  const {id}=command(sent.at(-1))
  emit({type:'picking',id})
  const rejected=assert.rejects(operation);abort.abort();await rejected
  assert.deepEqual(command(sent.at(-1)),{type:'cancel',id})
  const before=sent.length
  emit({type:'processing',id});emit({type:'reply',id,status:200,length:5})
  await tick()
  assert.equal(sent.length,before)
})
test.after(()=>{delete globalThis.window})
