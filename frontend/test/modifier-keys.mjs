import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {encode,decode} from '@msgpack/msgpack'
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
try {
  const page=await browser.newPage()
  const events=[]
  const face=[0,0,200,100],pixel=[1,1,1,1]
  const keys=['Left Ctrl','Right Alt','1'].map((name,i)=>[17+i,name,[i*20,50,15,20],''])
  await page.route('**/api/instances',r=>r.fulfill({json:{instances:[{id:'42',state:'running'}]}}))
  await page.route('**/api/instances/42/panel',r=>r.fulfill({
    contentType:'image/svg+xml',body:'<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100"/>'
  }))
  await page.routeWebSocket('**/ws?id=42',ws=>{
    ws.onMessage(bytes=>{
      const msg=decode(bytes)
      if(msg[0]==='key') events.push(msg.slice(1))
    })
    ws.send(Buffer.from(encode(['model',1,'Keyboard',face,face,keys,1,1,pixel,pixel,[],false,'',[0,0,0]])))
    ws.send(Buffer.from(encode(['frame',1,false,new Uint8Array(1),new Uint8Array(),[],0])))
  })
  await page.goto((process.env.EMU_URL||'http://127.0.0.1:8796')+'/emu/?id=42')
  await page.locator('canvas.lcd').waitFor({state:'attached',timeout:5000})
  const expected=[]
  async function check(code,down) {
    expected.push([code,down])
    for(let i=0;i<50 && events.length<expected.length;i++) await page.waitForTimeout(20)
    assert.deepEqual(events,expected)
  }
  const kb=page.keyboard
  await kb.down('ControlLeft')
  await check(17,true)
  await kb.down('ControlLeft')
  await kb.down('AltRight')
  await check(18,true)
  await kb.down('1')
  await check(19,true)
  await kb.up('ControlLeft')
  await check(17,false)
  await kb.up('1')
  await check(19,false)
  await page.evaluate(()=>window.dispatchEvent(new Event('blur')))
  await check(18,false)
  await kb.up('AltRight')
  await kb.press('ControlRight+1')
  await page.waitForTimeout(100)
  assert.deepEqual(events,expected)
  console.log('PASS modifier hold, repeat, simultaneous keys, blur and unbound shortcut')
} finally {await browser.close()}
