import { test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { ApiError, apiFetch, routes, wire, requestLimit } from '../packages/sdk/protocol.ts'

test('v1 client matches native message tags and limits', () => {
  const header=readFileSync(new URL('../../CasioEmuMsvc/src/Server/Protocol.hpp',import.meta.url),'utf8')
    .replace(/\s+/g,'')
  for(const [key,value] of Object.entries(wire)) {
    if(typeof value==='string') assert.ok(header.includes(key+'[]="'+value+'";'),key)
    else if(key!=='maxPacketBytes') assert.match(header,new RegExp(key+'='+value+'[,;]'))
  }
  assert.ok(header.includes('maxPacketBytes=256*1024+commandBytes;'))
  assert.equal(wire.maxPacketBytes,256*1024+wire.commandBytes)
  for(const [,op] of header.matchAll(/msg\[3\]=="(\w+)"/g))
    assert.ok(requestLimit(op)>wire.commandBytes,op)
  assert.equal(requestLimit('snapshotSave'),wire.snapshotLabelBytes)
  assert.equal(requestLimit('watch'),wire.commandBytes)
})

test('native HTTP failures retain status and typed error codes', async () => {
  const origin=process.env.EMU_URL || 'http://127.0.0.1:8796'
  const headers={Origin:'https://emu.example','X-Forwarded-Proto':'https'}
  for(const [path,options,status,code] of [
    ['/api/not-a-route',{},404,'not-found'],
    [routes.launch,{method:'POST',body:'bad-id'},400,'invalid'],
    [routes.plugins+'/ExamplePlugin',{method:'PUT',headers,body:'{}'},400,'invalid'],
    [routes.editor('0'),{headers},404,'not-found'],
    [routes.editor('0'),{method:'PUT',headers,body:'{'},400,'invalid'],
    [routes.importPackage,{method:'POST',headers},413,'payload-too-large'],
  ]) {
    await assert.rejects(apiFetch(origin+path,options),err=>{
      assert.ok(err instanceof ApiError)
      assert.deepEqual([err.status,err.code],[status,code],path)
      return true
    })
  }
  const response=await fetch(origin+routes.launch,{method:'POST',body:'bad-id'})
  assert.match(response.headers.get('content-type'),/application\/json/)
  assert.deepEqual(await response.json(),{error:'invalid'})
})
