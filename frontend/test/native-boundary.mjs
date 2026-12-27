// Only the Python harness creates these synthetic models and owned processes.
import assert from 'node:assert/strict'
import {stat} from 'node:fs/promises'
import {join} from 'node:path'
import {setTimeout as delay} from 'node:timers/promises'
import {decode} from '@msgpack/msgpack'
import {base, connect, models, until} from './debug-client.mjs'

const modelDir = process.env.CASIOEMU_TEST_MODELS
assert.ok(modelDir && process.env.EMU_URL)
const byFolder = name => {
  const result = models.find(m => m.folder === name)
  assert.ok(result, name)
  return result
}
const url = model => base + '/api/instances/' + model.id
const start = async model => {
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status, 204)
  const c = connect(model.id)
  c.ws.addEventListener('message', event => {
    const msg = decode(event.data)
    if (msg[0] === 'model') c.model = msg
  })
  await until(() => c.model && c.frame)
  c.send('pause',true)
  await until(() => c.frame[2])
  return c
}
const stop = async model => assert.equal((await fetch(url(model), {method:'DELETE'})).status, 204)
const tool = async (client, ...args) => {
  const out = await client.debug('tool', ...args)
  assert.equal(out.error,'',args[0])
  return out.data
}
const peek = async (client, space, addr) => (await tool(client, 'memory', space, addr, 1)).data[0]
const write = (client, space, addr, value) => tool(client,'poke',space,addr,value)
const svg = byFolder('fixture-svg'), aModel = byFolder('fixture-cwii'), flash = byFolder('fixture-5800p')
let a, b, s, f
try {
  a = await start(aModel)
  s = await start(svg)
  f = await start(flash)
  assert.deepEqual(s.model[5].map(k => k[0]), [0x11])
  assert.equal(s.model[5][0][2][0], 4)
  assert.ok(s.model[5][0][2][2] >= 19)
  assert.ok(s.model[10].some(icon => icon?.[3] === 'rsd_s'))
  for (const client of [a, s, f]) {
    assert.equal(client.frame[3].length, client.model[6] * client.model[7])
    assert.equal(client.frame[4].length, client.model[10].length)
  }
  // Two clients press the same contact. Disconnecting one does not release
  // a contact held by the other; disconnecting the last owner does.
  b = connect(aModel.id)
  await until(() => b.frame)
  a.send('key', 0x11, true)
  await until(() => a.frame[5].includes(0x11))
  b.send('key', 0x11, true)
  await delay(65)
  a.send('key', 0x11, false)
  await delay(65)
  assert.ok(b.frame[5].includes(0x11))
  assert.ok(!s.frame[5].includes(0x11))
  b.ws.close()
  await until(() => !a.frame[5].includes(0x11))
  const ki=await peek(a,'All',0xf040)
  assert.ok((await a.debug('tool','configure','factory_test',2)).error)
  for(let i=0;i<2;i++){
    assert.equal((await tool(a,'configure','factory_test',1)).factory_test,true)
    assert.equal(await peek(a,'All',0xf040),0xe7)
  }
  assert.equal((await tool(s,'hardware')).factory_test,false)
  assert.equal((await tool(a,'configure','factory_test',0)).factory_test,false)
  assert.equal(await peek(a,'All',0xf040),ki)
  const x = 0x9010
  const old = await peek(a, 'Ram', x)
  const outside = await peek(s, 'Ram', x)
  const snap = await tool(a,'snapshotSave',0,'boundary smoke')
  const preview = await tool(a,'snapshotPreview',snap)
  assert.deepEqual(Array.from(preview.subarray(0,4)), [76,67,68,1])
  assert.equal(preview.length,a.frame[3].length+a.frame[4].length+4)
  await write(a,'Ram',x,old ^ 0xff)
  await tool(a,'snapshotLoad',snap)
  assert.equal(await peek(a,'Ram',x),old)
  assert.equal(await peek(s,'Ram',x),outside)
  assert.equal(a.frame[2],true)
  const flashFile = join(modelDir,flash.folder,'flash.dmp')
  const startFlash = (await stat(flashFile)).mtimeMs
  // Models are paused, but the monotonic host clock must still persist RAM
  // and Flash without audio, display, or an SDL timer subsystem.
  await write(a,'Ram',x,0x5a)
  await delay(10600)
  assert.equal((await stat(join(modelDir,aModel.folder,'ram.dmp'))).size,0x6000)
  assert.ok((await stat(flashFile)).mtimeMs > startFlash)
  a.ws.close(); a = undefined
  await stop(aModel)
  a = await start(aModel)
  assert.equal(await peek(a,'Ram',x),0x5a)
} finally {
  for (const client of [a,b,s,f]) client?.ws.close()
  for (const model of [aModel,svg,flash]) await stop(model)
}
console.log('PASS native frame, SVG geometry, concurrent contact ownership, snapshot, autosave, and restart')
