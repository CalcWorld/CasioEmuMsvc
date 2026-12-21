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
const configure=async (enabled,settings)=>{
  const res=await fetch(url+'/api/plugins/PythonPlugin',{method:'PUT',
    headers:{Origin:url,'X-CasioEmu-Local-Manager':'1'},body:JSON.stringify({enabled,settings})})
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
  await configure(true,{...plugin.settings,timeoutMs:500,refreshHz:10})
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
  await input.fill('x+1')
  await input.press('Enter')
  await expectOutput('42')
  await input.press('ArrowUp')
  assert.equal(await input.inputValue(),'x+1')
  await input.fill('help')
  await input.press('Enter')
  await expectOutput('set_memory_read_callback')
  await input.fill('clear')
  await input.press('Enter')
  await page.waitForFunction(()=>document.querySelector('emu-console')?.shadowRoot.querySelector('pre').textContent==='')
  let requestId=2
  async function debug(...command){
    const id=++requestId
    socket.send(encode(['debug',id,...command]))
    const result=await packet('debug',id)
    assert.equal(result[2],'',JSON.stringify(command))
    return result
  }
  await run("emu.pause()\nassert emu is emulator\nemu.set_reset_callback(lambda: print('reset-event'))\nprint('armed')")
  await expectOutput('armed')
  socket.send(encode(['reset']))
  await expectOutput('reset-event')
  await run("emu.pause()\nemu.set_reset_callback(None)\nprint('ready')")
  await expectOutput('ready')
  // After reset retire the pending reset vector before writing PC.
  await debug('step')
  const base=0x1200
  // BL 1208, BRK, padding, L R0,[D010], ST R0,[D010], RT.
  const program=[1,240,8,18,255,255,0,0,16,144,16,208,17,144,16,208,31,254]
  const saved=(await debug('tool','memory','Rom',base,program.length))[6].data
  const patch=async bytes=>{
    for(const [i,b] of bytes.entries())await debug('tool','poke','Rom',base+i,b)
  }
  try {
    await patch(program)
    await debug('write','CSR',0)
    await debug('write','PC',base)
    await debug('write','PSW',0)
    await run([
      'from types import SimpleNamespace',
      'seen=[]',
      'old=emu.read_memory(a)',
      'emu.set_instruction_callback(lambda before,after: SimpleNamespace(should_break=True),pc=0x1200)',
      'emu.set_call_callback(lambda pc,lr: seen.append(("call",pc,lr)))',
      'emu.set_return_callback(lambda pc,lr: seen.append(("return",pc,lr)))',
      'emu.set_memory_read_callback(lambda addr,val: {"handled":addr==a,"value":old^1},start=a,end=a+1)',
      'emu.set_memory_write_callback(lambda addr,val: seen.append(("write",addr,val)) or True,start=a,end=a+1)',
      'emu.set_brk_callback(lambda i: seen.append(("brk",i)) or True)',
      'emu.set_interrupt_callback(lambda i: seen.append(("irq",i,emu.read_register("PC"))) or SimpleNamespace(handled=True))',
      'emu.raise_interrupt(5)',
      'emu.resume()',
      'print("started")'
    ].join('\n'))
    await expectOutput('started')
    const paused=await debug('read')
    assert.ok(paused[3])
    assert.equal(paused[5].find(r=>r[0]==='PC')[1],base+8)
    for(let i=0;i<4;i++)await debug('step')
    await run([
      'print(seen)',
      'assert ("irq",5,0x1200) in seen',
      'assert ("call",0x1208,0x1204) in seen',
      'assert ("write",a,old^1) in seen and emu.read_memory(a)==old',
      'assert any(x[0]=="return" and x[2]==0x1204 for x in seen)',
      'assert any(x[0]=="brk" for x in seen)',
      'for name in dir(emu):',
      '    if name.endswith("_callback"): getattr(emu,name)(None)',
      'print("hooks verified")'
    ].join('\n'))
    await expectOutput('hooks verified')
  } finally {
    await patch(saved)
    socket.send(encode(['reset']))
  }
  await run([
    'def once(before,after):',
    '    emu.set_instruction_callback(None)',
    '    print("once",before,after)',
    '    return True',
    'emu.set_instruction_callback(once)',
    'emu.resume()'
  ].join('\n'))
  await expectOutput('once')
  assert.equal((await debug('read'))[3],true)
  await run("emu.set_reset_callback(lambda: None)\nprint('watching')")
  await expectOutput('watching')
  await panel.getByText('Run',{exact:true}).waitFor()
  await panel.getByText('Stop',{exact:true}).click()
  await panel.getByText('Stop',{exact:true}).waitFor({state:'hidden'})
  await run("emu.set_interrupt_callback(lambda i: 1/0)\nemu.raise_interrupt(5)")
  await expectOutput('ZeroDivisionError')
  await run("emu.set_interrupt_callback(lambda i: __import__('time').sleep(3))\nemu.raise_interrupt(5)")
  await expectOutput('Callback timed out: interrupt')
  socket.close()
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
  console.log('PASS Python console, memory, registers, history, all eight hooks, timeout, background execution and interruption')
} catch(e) {
  console.error(errors,(await panel.textContent({timeout:500}).catch(()=>''))?.slice(-400),
    (await log.textContent({timeout:500}).catch(()=>''))?.slice(-600))
  throw e
} finally {
  await browser.close()
  if(launched)await fetch(url+'/api/instances/'+model.id,{method:'DELETE'})
  await configure(plugin.enabled,plugin.settings)
}
