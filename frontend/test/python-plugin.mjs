import {encode,decode} from '@msgpack/msgpack'
import assert from 'node:assert/strict'
import { createRequire } from 'node:module'

const {chromium}=createRequire(import.meta.url)('playwright')
const url=process.env.EMU_URL
assert.ok(url && new URL(url).hostname==='127.0.0.1')
const get=async path=>(await fetch(url+path)).json()
const plugin=(await get('/api/plugins')).find(p=>p.id==='PythonPlugin')
const model=(await get('/api/local/models')).models.find(m=>m.folder===process.argv[2])
assert.equal(model?.state,'off','Provide a stopped ClassWiz model folder')
const configure=async enabled=>{
  const res=await fetch(url+'/api/plugins/PythonPlugin',{method:'PUT',
    headers:{Origin:url,'X-CasioEmu-Local-Manager':'1'},body:JSON.stringify({enabled,settings:{}})})
  assert.equal(res.status,204)
}
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
let launched=false
const page=await browser.newPage({locale:'en-US'})
page.setDefaultTimeout(6500)
const errors=[]
page.on('pageerror',e=>errors.push(e.message))
page.on('console',m=>{if(m.text().startsWith('DivKit '))errors.push(m.text())})
const panel=page.locator('#panel-plugin-PythonPlugin')
const log=panel.getByRole('log')
const input=panel.locator('emu-command input')
const editor=panel.locator('.cm-content')
const tab=page.locator('#tab-plugin-PythonPlugin')
async function run(source){
  await editor.click()
  await editor.press('ControlOrMeta+a')
  await page.keyboard.insertText(source)
  await editor.press('ControlOrMeta+Enter')
}
async function expectOutput(value){
  await log.filter({hasText:value}).waitFor()
}
try {
  if(!plugin.enabled)await configure(true)
  const res=await fetch(url+'/api/local/launch',{method:'POST',body:model.id})
  assert.ok(res.ok)
  launched=true
  // A socket without a matching browser Origin cannot enumerate, invoke or sample Python.
  const socket=new WebSocket(url.replace('http','ws')+'/ws?id='+model.id)
  socket.binaryType='arraybuffer'
  const packets=[]
  socket.onmessage=e=>packets.push(decode(new Uint8Array(e.data)))
  await new Promise((resolve,reject)=>{socket.onopen=resolve;socket.onerror=reject})
  socket.send(encode(['debug',1,'tool','plugins']))
  socket.send(encode(['debug',2,'tool','plugin','PythonPlugin','{"action":"open"}']))
  socket.send(encode(['subscribe',1,1,10,'plugin','PythonPlugin','console']))
  const packet=async(type,id)=>{
    for(let n=0;n<100;n++){
      const result=packets.find(p=>p[0]===type&&p[1]===id)
      if(result)return result
      await page.waitForTimeout(30)
    }
    throw Error('Missing '+type+' packet')
  }
  assert.ok(!(await packet('debug',1))[6].some(t=>t.id==='PythonPlugin'))
  assert.equal((await packet('debug',2))[2],'invalid')
  assert.equal((await packet('update',1))[4],'invalid')
  const code=packets.find(p=>p[0]==='model')[5].find(k=>k[0]>0&&k[0]<64)[0]
  await page.goto(url+'/debugger/#?id='+model.id)
  await tab.click()
  await run("import emulator as e\ne.pause()\nassert e.is_paused()\nassert isinstance(e.read_register('PC'),int)\na=0xd010\nold=e.read_memory(a)\ntry:\n    e.write_memory(a,old^1)\n    assert e.read_memory(a)==old^1\nfinally:\n    e.write_memory(a,old)\n    e.resume()\nprint(e.get_battery_voltage(), e.get_solar_voltage())\nx=41\nprint('通过 @{x}')")
  await expectOutput('通过 @{x}')
  await run('e.key_press_code('+code+')\nprint("pressed")')
  await expectOutput('pressed')
  await page.waitForTimeout(120)
  assert.ok(packets.filter(p=>p[0]==='frame').at(-1)[5].includes(code))
  await run('e.key_release_all()\nprint("released")')
  await expectOutput('released')
  await page.waitForTimeout(120)
  assert.ok(!packets.filter(p=>p[0]==='frame').at(-1)[5].includes(code))
  socket.close()
  await input.fill('x+1')
  await input.press('Enter')
  await expectOutput('42')
  await input.press('ArrowUp')
  assert.equal(await input.inputValue(),'x+1')
  await run('raise ValueError("recovery")')
  await expectOutput('ValueError: recovery')
  await run("import time\ntime.sleep(0.5)\nprint('background')\nwhile True: pass")
  await page.locator('#tab-plugin-ExamplePlugin').click()
  await page.waitForTimeout(850)
  await tab.click()
  await expectOutput('background')
  await panel.getByText('Stop',{exact:true}).click()
  await panel.getByText('Run',{exact:true}).waitFor()
  await run("print('restarted', 'x' in globals())")
  await expectOutput('restarted False')
  await run("while True: print('洪水'*1024)")
  await expectOutput('洪水')
  await page.waitForTimeout(450)
  await panel.getByText('Stop',{exact:true}).click()
  await panel.getByText('Run',{exact:true}).waitFor()
  assert.ok(Buffer.byteLength(await log.textContent())<=32768)
  await panel.getByText('Clear',{exact:true}).click()
  await page.waitForTimeout(300)
  assert.equal(await log.textContent(),'')
  assert.deepEqual(errors,[])
  console.log('PASS Python console, memory, registers, history, background execution and interruption')
} catch(e) {
  console.error(errors,(await panel.textContent({timeout:500}).catch(()=>''))?.slice(-400),
    (await log.textContent({timeout:500}).catch(()=>''))?.slice(-600))
  throw e
} finally {
  await browser.close()
  if(launched)await fetch(url+'/api/instances/'+model.id,{method:'DELETE'})
  if(!plugin.enabled)await configure(false)
}
