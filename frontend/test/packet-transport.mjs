import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import test from 'node:test'
import {setImmediate as tick} from 'node:timers/promises'
import {openConnection,pasteText} from '../packages/sdk/transport.ts'

test('WebKit relay transfers binary packets and retries a failed read before credit',async t=>{
  const view=new EventTarget(), document=new EventTarget()
  const location=new URL('casioemu://app/emu/')
  const sent=[], received=[]
  let bytes, transferred
  const binding='17'
  const realm={casioNativeBinding:Promise.resolve(binding)}
  const handlers={casio:{postMessage:value=>sent.push(JSON.parse(value))}}
  globalThis.window=Object.assign(view,{location,document,setTimeout,clearTimeout,
    webkit:{messageHandlers:handlers},
    postMessage(data,origin,transfer){
      view.dispatchEvent(Object.assign(new Event('message'),{source:view,data:structuredClone(data,{transfer})}))
    }})
  t.after(()=>{delete globalThis.window})
  // Exercise the actual isolated-world relay through each host's virtual scheme.
  const source=readFileSync(new URL('../../CasioEmuMsvc/src/WebView/WebKitHost.hpp',import.meta.url),'utf8')
  const relay=source.split('R"JS(')[1].split(')JS"')[0]
  const fetchPacket=async (url,options)=>{
    assert.equal(url,'casioemu://app/_packet/'+id+(realm.casioNativeBinding?'?view='+binding:''))
    assert.equal(options.cache,'no-store')
    const response=new Response(bytes,{status:bytes?200:404})
    return {ok:response.ok,arrayBuffer:async()=>transferred=await response.arrayBuffer()}
  }
  new Function('globalThis','window','document','location','fetch',relay)(realm,view,document,location,fetchPacket)
  const connection=openConnection('123')
  connection.onmessage=({data})=>received.push([...new Uint8Array(data)])
  let {id,binary}=sent[0]
  assert.equal(binary,true)
  const emit=msg=>view.dispatchEvent(new CustomEvent('casio-native',{detail:{id,...msg}}))
  emit({type:'opened'})
  const packet={type:'packet',binary:true,length:3}
  bytes=Uint8Array.of(0,128,255).buffer
  emit(packet)
  await tick()
  assert.deepEqual(received,[[0,128,255]])
  assert.equal(transferred.byteLength,0)
  assert.equal(sent.at(-1).type,'credit')
  bytes=null
  emit(packet)
  await tick()
  assert.equal(sent.at(-1).type,'fallback')
  emit({type:'packet',payload:'AQID'})
  assert.deepEqual(received[1],[1,2,3])
  assert.equal(sent.at(-1).type,'credit')
  connection.close()

  const second=openConnection('124')
  id=sent.at(-1).id
  emit({type:'opened'})
  bytes=new ArrayBuffer(2)
  emit(packet)
  await tick()
  assert.equal(sent.at(-1).type,'fallback','reject a truncated buffer')
  second.close()

  const third=openConnection('125')
  id=sent.at(-1).id
  emit({type:'opened'})
  bytes=new ArrayBuffer(3)
  emit(packet)
  third.close()
  await tick()
  assert.equal(sent.at(-1).type,'close','no credit after disconnect')

  // Cocoa already associates the request with its own WKWebView and uses no GTK document binding.
  delete realm.casioNativeBinding
  const mac=openConnection('126')
  mac.onmessage=connection.onmessage
  id=sent.at(-1).id
  emit({type:'opened'})
  bytes=Uint8Array.of(8,9,10).buffer
  emit(packet)
  await tick()
  assert.deepEqual(received.at(-1),[8,9,10])
  assert.equal(sent.at(-1).type,'credit')
  mac.close()

  globalThis.location=location
  t.after(()=>delete globalThis.location)
  document.hasFocus=()=>true
  handlers.casio.postMessage=value=>sent.push(value)
  const paste=pasteText({isTrusted:true})
  const request=sent.at(-1)
  assert.match(request,/^paste-text:\d+$/)
  emit({type:'paste-text',id:Number(request.split(':')[1]),payload:'A0 00'})
  assert.equal(await paste,'A0 00')
  document.hasFocus=()=>false
  document.dispatchEvent(new CustomEvent('casio-native-request',{detail:'paste-text:999'}))
  assert.equal(sent.at(-1),request)
})
