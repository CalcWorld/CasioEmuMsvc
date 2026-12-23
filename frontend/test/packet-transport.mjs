import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import test from 'node:test'
import {setImmediate as tick} from 'node:timers/promises'
import {openConnection} from '../packages/sdk/transport.ts'

test('WebKit relay transfers binary packets and retries a failed read before credit',async t=>{
  const view=new EventTarget(), document=new EventTarget()
  const location=new URL('casioemu://app/emu/')
  const sent=[], received=[]
  let bytes
  const handlers={
    casio:{postMessage:value=>sent.push(JSON.parse(value))},
    casioPacket:{postMessage:id=>{
      assert.equal(id,sent.findLast(m=>m.type==='open').id)
      if(!bytes)throw Error('No buffer')
      return bytes
    }}
  }
  globalThis.window=Object.assign(view,{location,document,setTimeout,clearTimeout,
    webkit:{messageHandlers:handlers},
    postMessage(data,origin,transfer){
      view.dispatchEvent(Object.assign(new Event('message'),{source:view,data:structuredClone(data,{transfer})}))
    }})
  t.after(()=>{delete globalThis.window})
  // Exercise the actual isolated-world relay with a stand-in for WebKit's native reply.
  const source=readFileSync(new URL('../../CasioEmuMsvc/src/WebView/WebKitHost.hpp',import.meta.url),'utf8')
  const relay=source.split('R"JS(')[1].split(')JS"')[0]
  const fetchPacket=async url=>{
    assert.equal(url,'casioemu://app/_packet/'+id)
    return new Response(Uint8Array.of(8,9,10))
  }
  new Function('window','document','location','fetch',relay)(view,document,location,fetchPacket)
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
  assert.equal(bytes.byteLength,0)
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

  // WKWebView has the same relay and a local URL scheme instead of casioPacket.
  delete handlers.casioPacket
  const mac=openConnection('126')
  mac.onmessage=connection.onmessage
  id=sent.at(-1).id
  emit({type:'opened'})
  emit(packet)
  await tick()
  assert.deepEqual(received.at(-1),[8,9,10])
  assert.equal(sent.at(-1).type,'credit')
  mac.close()
})
