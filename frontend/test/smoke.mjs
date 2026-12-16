// Node 22+. Use a dedicated launcher. This presses keys on the selected models.
import assert from 'node:assert/strict'
import { setTimeout as delay } from 'node:timers/promises'
import { encode, decode } from '@msgpack/msgpack'
const base = process.env.EMU_URL || 'http://127.0.0.1:8796'
const list = async () => (await (await fetch(base+'/api/local/models')).json()).models
const until = async (predicate, timeout=4000) => {
  const limit = Date.now()+timeout
  do {
    if (predicate()) return
    await delay(20)
  } while (Date.now()<limit)
  throw Error('Timeout: '+predicate)
}
async function connect(id) {
  const ws = new WebSocket(base.replace(/^http/,'ws')+'/ws?id='+id)
  const client = { ws, send: (...message) => ws.send(encode(message)) }
  ws.binaryType = 'arraybuffer'
  ws.onmessage = e => {
    const msg = decode(e.data)
    if (msg[0] === 'model') client.model = msg
    else if (msg[0] === 'frame') client.frame = msg
  }
  try { await until(() => client.model && client.frame) }
  catch (err) { ws.close(); throw err }
  return client
}
async function run(m) {
  const endpoint = base+'/api/instances/'+m.id
  let a,b
  try {
    const image = await fetch(endpoint+'/panel')
    assert.ok(image.ok && (await image.arrayBuffer()).byteLength)
    assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id})).status,204)
    a = await connect(m.id)
    const [,version,name,,,buttons,w,h,,,icons,board] = a.model
    assert.equal(version,1)
    assert.equal(board,m.board)
    assert.equal(a.frame[3].length,w*h)
    assert.equal(a.frame[4].length,icons.length)
    if (board) assert.ok(buttons.some(k=>k[3]))
    const codes = [...new Set(buttons.map(k=>k[0]).filter(c=>c<254))]
    assert.ok(codes.length>=2)
    const [x,y] = ['1','2'].map((label,i)=>buttons.find(k=>k[1]===label)?.[0] ?? codes[i])
    b = await connect(m.id)
    a.send('key',x,true)
    a.send('key',y,true)
    await until(()=>b.frame[5].includes(x) && b.frame[5].includes(y))
    b.send('key',x,true)
    await delay(80)
    a.ws.close()
    await until(()=>b.frame[5].includes(x) && !b.frame[5].includes(y))
    b.send('key',x,false)
    await until(()=>!b.frame[5].length)
    b.send('pause',true)
    await until(()=>b.frame[2])
    a = await connect(m.id)
    assert.ok(a.frame[2])
    b.send('pause',false)
    await until(()=>!a.frame[2])
    await delay(m.hardware===11 ? 1800 : 550)
    const tap = async (label, fallback) => {
      const key = buttons.find(k=>k[1]===label) ?? buttons.find(k=>k[0]===fallback)
      if (!key) return
      b.send('key',key[0],true)
      await delay(90)
      b.send('key',key[0],false)
      await delay(245)
    }
    // CW II resumes the last application, which can be a menu ignoring '7'.
    if (m.hardware===5) {
      await tap('Home',23)
      // Chinese CW II has numbered apps. Other CW home screens use OK.
      if (m.folder.startsWith('fx-999CN')) await tap('1',0)
      else await tap('OK',54)
    }
    if (m.hardware===11) await tap('Escape')
    await tap('Space',m.hardware===5 ? 66 : undefined)
    const before = a.frame
    if (m.hardware===10 && !buttons.some(k=>k[1]==='7')) {
      b.send('key',2,true)
      await delay(120)
      b.send('key',2,false)
      await delay(350)
    } else await tap('7',m.hardware===5 ? 2 : undefined)
    const delta = [3,4].map(i=>a.frame[i].filter((p,j)=>Math.abs(p-before[i][j])>50).length)
    if (buttons.some(k=>k[1]==='7') || [5,10].includes(m.hardware))
      assert.ok(delta[0]+delta[1]>0, 'No LCD change after input')
    console.log('PASS',m.folder, name, w+'x'+h, 'icons',icons.filter(Boolean).length,'delta',delta)
  } finally {
    a?.ws.close()
    b?.ws.close()
    if (m.state==='off') {
      assert.ok((await fetch(endpoint,{method:'DELETE'})).ok)
      assert.equal((await list()).find(x=>x.id===m.id).state,'off')
    }
  }
}
const models = await list()
const names = process.argv.slice(2)
const selected = names.length ? names.map(prefix=>models.find(m=>m.folder===prefix) ?? models.find(m=>m.folder.startsWith(prefix))) :
  [...new Set(models.map(m=>m.hardware))].map(id=>models.find(m=>m.hardware===id && m.state==='off'))
for (let i=0;i<selected.length;i+=3) {
  await Promise.all(selected.slice(i,i+3).map(async m=>{
    try { assert.ok(m); await run(m) }
    catch(e){ console.error('FAIL',m?.folder,e.message); process.exitCode=1 }
  }))
}
