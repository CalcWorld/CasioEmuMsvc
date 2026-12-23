import assert from 'node:assert/strict'
import { createRequire } from 'node:module'
import { decode } from '@msgpack/msgpack'
const {chromium}=createRequire(import.meta.url)('playwright')
const url=process.env.EMU_URL
assert.ok(url,'Set EMU_URL to a local test server')
const get=async path=>(await fetch(url+path)).json()
const plugins=await get('/api/plugins')
const example=plugins.find(p=>p.id==='ExamplePlugin')
const mcp=plugins.find(p=>p.id==='MCP')
assert.ok(example?.enabled && mcp && !mcp.failure)
assert.equal((await fetch(url+'/api/plugins/MCP',{method:'PUT',body:'{}'})).status,400)
assert.equal((await fetch(url+'/api/plugins/MCP',{method:'PUT',
  headers:{Origin:url},body:'{"enabled":true,"settings":{"readOnly":"no"}}'})).status,400)
const endpoint=mcp.activePort ? 'http://127.0.0.1:'+mcp.activePort+'/mcp' : url+'/mcp'
const post=async(method,params={},id=1)=>fetch(endpoint,{method:'POST',
  headers:{Origin:'https://emu.example','X-Forwarded-Proto':'https','X-Forwarded-For':'192.0.2.1','content-type':'application/json',accept:'application/json, text/event-stream'},
  body:JSON.stringify({jsonrpc:'2.0',id:id??undefined,method,params})})
async function rpc(method,params){
  const response=await post(method,params)
  assert.equal(response.status,200)
  const msg=await response.json()
  assert.equal(msg.id,1)
  assert.ok(!msg.error,JSON.stringify(msg))
  return msg.result
}
async function call(name,args={}){
  const result=await rpc('tools/call',{name,arguments:args})
  assert.equal(result.isError,false,result.content[0].text)
  return JSON.parse(result.content[0].text)
}
const models=(await get('/api/local/models')).models
const folders=process.argv.slice(2)
assert.equal(folders.length,2,'Provide two different, stopped model folders')
const ids=folders.map(folder=>{
  const entry=models.find(m=>m.folder===folder)
  assert.equal(entry?.state,'off')
  return entry.id
})
assert.notEqual(...ids)
const started=[]
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const errors=[]
const context=await browser.newContext({locale:'en-US',viewport:{width:1360,height:760}})
async function pageAt(path,actions=[],replies=[]){
  const page=await context.newPage()
  page.setDefaultTimeout(6000)
  page.on('pageerror',error=>errors.push(error.message))
  page.on('console',message=>{
    if(message.text().startsWith('DivKit '))errors.push(message.text())
  })
  await page.route('**/api/startup',route=>route.fulfill({status:204}))
  page.on('websocket',socket=>{
    socket.on('framesent',({payload})=>{
      const packet=decode(payload)
      if(packet[3]==='plugin')actions.push(JSON.parse(packet[5]))
    })
    socket.on('framereceived',({payload})=>{
      const packet=decode(payload)
      if(packet[0]==='debug' && packet[6]?.variables?.reading)replies.push(packet[6])
    })
  })
  await page.goto(url+path)
  return page
}
try {
  const manager=await pageAt('/')
  await manager.locator('nav').getByText('Plugins',{exact:true}).click()
  await manager.locator('.plugin-manager b').getByText('MCP').waitFor()
  assert.equal(await manager.locator('.cards').count(),0)
  for(const id of ids){
    assert.equal((await fetch(url+'/api/local/launch',{method:'POST',body:id})).status,204)
    started.push(id)
  }
  for(const [index,id] of [ids[0],ids[1],ids[0]].entries()){
    const actions=[]
    const replies=[]
    const page=await pageAt('/debugger/#?id='+id,actions,replies)
    const tab=page.locator('#tab-plugin-ExamplePlugin')
    await tab.click()
    const panel=page.locator('#panel-plugin-ExamplePlugin')
    await panel.getByText(index===2?'#1':'#0',{exact:true}).waitFor()
    const select=panel.getByRole('combobox')
    const original=await select.elementHandle()
    const editor=panel.getByRole('textbox',{name:'Register list'})
    const log=panel.getByRole('log')
    await editor.waitFor()
    assert.equal(await log.innerText(),'')
    const name=await select.inputValue()
    await editor.click()
    await page.keyboard.press('Control+a')
    await page.keyboard.insertText('# watch @{literal}\n'+name)
    await page.keyboard.press('Control+Enter')
    const output=await log.elementHandle()
    await page.waitForFunction(el=>el.textContent.trim().split('\n').length>=2,output)
    assert.ok((await log.innerText()).includes(name+'='))
    assert.ok(await editor.evaluate(el=>el.getRootNode().activeElement===el))
    if(index===0){
      await page.locator('#tab-watch').click()
      await page.waitForTimeout(100)
      const saved=await output.textContent()
      await page.waitForTimeout(500)
      assert.equal(await output.textContent(),saved)
      await tab.click()
      await page.waitForFunction(([el,n])=>el.textContent.length>n,[output,saved.length])
    }
    await panel.getByRole('button',{name:'Stop',exact:true}).click()
    await panel.getByRole('button',{name:'Watch',exact:true}).waitFor()
    await panel.getByRole('button',{name:'Clear',exact:true}).click()
    await page.waitForTimeout(350)
    assert.equal(await log.innerText(),'')
    if(index===0){
      await editor.click()
      await page.keyboard.press('Control+a')
      await page.keyboard.insertText('INVALID')
      await panel.getByRole('button',{name:'Watch',exact:true}).click()
      await panel.getByText(example.locales.en_US.invalid).waitFor()
      await panel.getByRole('button',{name:'Refresh'}).click()
      await panel.getByText('#1',{exact:true}).waitFor()
      await panel.getByRole('button',{name:'Reset'}).click()
      await panel.getByText('#0',{exact:true}).waitFor()
      const [reg]=await select.selectOption({index:1})
      await select.focus()
      await panel.getByRole('button',{name:'Refresh'}).evaluate(el=>el.click())
      await panel.getByText('#1',{exact:true}).waitFor()
      assert.ok(await original.evaluate(el=>el===document.activeElement))
      assert.deepEqual(actions.at(-1),{action:'sample',values:{reg}})
      assert.ok(actions.some(a=>a.action==='inspect' && a.values.reg===reg))
      assert.equal(replies.filter(r=>r.document).length,1)
      assert.ok(replies[0].document.card.states.length)
      assert.ok((await panel.innerText()).includes(reg+' = '+replies.at(-1).variables.reading))
      await page.locator('.dock-picker select').first().selectOption('right')
      await page.waitForFunction(()=>document.querySelectorAll('.dock-picker').length===2)
      await panel.waitFor()
      const settings=manager.locator('nav button').last()
      const pluginTab=manager.locator('nav button').nth(-2)
      await settings.click()
      const language=manager.locator('.settings select[name=language]')
      const theme=manager.locator('.settings select[name=theme]')
      for(const mode of ['dark','light']){
        await theme.selectOption(mode)
        await page.waitForFunction(mode=>document.documentElement.dataset.theme===mode,mode)
        await page.waitForFunction(()=>{
          // DivKit paints the selected value in a label over the native select.
          const label=document.querySelector('#panel-plugin-ExamplePlugin select')?.previousElementSibling
          if(!label)return false
          const probe=document.createElement('span')
          probe.style.color='var(--text)'
          document.body.append(probe)
          const match=getComputedStyle(probe).color===getComputedStyle(label).color
          probe.remove()
          return match
        })
        assert.equal(await select.inputValue(),reg)
        assert.ok(await original.evaluate(el=>el.isConnected))
        assert.equal(actions.filter(a=>a.action==='open').length,1)
      }
      await theme.selectOption('system')
      const languages=await language.locator('option').evaluateAll(options=>options.map(o=>o.value))
      for(const id of languages){
        const dict=example.locales[id]
        assert.ok(dict?.name && dict.description && dict.register && dict.samples && dict['settings.hex'],id)
        await settings.click()
        await language.selectOption(id)
        await pluginTab.click()
        await page.getByRole('tab',{name:dict.name,exact:true}).waitFor()
        await manager.locator('.plugin-manager article').getByText(dict.name,{exact:true}).waitFor()
        await manager.getByText(dict.description,{exact:true}).waitFor()
        await manager.locator('[data-plugin="ExamplePlugin"] .card-actions button').first().click()
        await manager.getByLabel(dict['settings.hex']).waitFor()
        await manager.keyboard.press('Escape')
        await panel.getByLabel(dict.register,{exact:true}).waitFor()
        assert.equal(await panel.getByRole('textbox',{name:dict.list}).innerText(),'INVALID')
        await panel.getByRole('button',{name:dict.watch,exact:true}).waitFor()
        await panel.getByText(dict.samples,{exact:true}).waitFor()
        assert.equal(await page.locator('.dock-picker').count(),2)
        assert.ok(await panel.getByText('#1',{exact:true}).isVisible())
        assert.equal(await select.inputValue(),reg)
        assert.ok(await original.evaluate(el=>el.isConnected))
        assert.equal(actions.filter(a=>a.action==='open').length,1)
      }
      await settings.click()
      await language.selectOption('en_US')
      await pluginTab.click()
    }
    await page.close()
  }
  assert.deepEqual(errors,[])
  if(mcp.running){
    assert.equal((await fetch(endpoint)).status,405)
    assert.ok((await rpc('initialize',{protocolVersion:'2025-11-25',clientInfo:{name:'test',version:'1'},capabilities:{}})).capabilities.tools)
    assert.equal((await post('notifications/initialized',{},null)).status,202)
    const {tools}=await rpc('tools/list')
    const writable=tools.some(t=>t.name==='pause')
    const names=new Set(tools.map(t=>t.name))
    assert.equal(names.size,tools.length)
    for(const name of ['read_code','list_keys','list_snapshots','request_screenshot','list_memory_breakpoints'])
      assert.ok(names.has(name),name)
    for(const name of ['write_code','save_snapshot','press_key','set_recording','set_address_lock'])
      assert.equal(names.has(name),writable,name)
    if(!writable)assert.ok(tools.every(t=>t.annotations.readOnlyHint))
    const ambiguous=await rpc('tools/call',{name:'get_status',arguments:{}})
    assert.ok(ambiguous.isError)
    assert.match(ambiguous.content[0].text,/instanceId/)
    if(!writable)assert.equal((await (await post('tools/call',{name:'pause',arguments:{instanceId:ids[0]}})).json()).error.code,-32602)
    assert.ok((await rpc('tools/call',{name:'get_status',arguments:{instanceId:'invalid'}})).isError)
    const {instances}=await call('list_instances')
    for(const instanceId of ids){
      assert.ok(instances.some(i=>i.id===instanceId))
      const args={instanceId}
      const state=await call('get_status',args)
      assert.ok(state.registers.length)
      assert.equal(state.instanceId,instanceId)
      const image=await rpc('tools/call',{name:'request_screenshot',arguments:args})
      assert.equal(image.content[0].mimeType,'image/png')
      assert.ok(image.content[0].data.startsWith('iVBORw0KGgo'))
      assert.equal(typeof image.structuredContent.statusAlpha,'object')
      const keys=await call('list_keys',args)
      assert.ok(keys.length)
      const {spaces}=await call('get_capabilities',args)
      const space=spaces[0]
      if(spaces.some(([name])=>name==='Rom')){
        const words=await call('read_code',{...args,address:0,count:2})
        assert.equal(words.length,2)
        assert.ok(words.every(v=>Number.isInteger(v) && v>=0 && v<=65535))
      }
      assert.equal((await call('read_memory',{...args,space:space[0],address:space[1],length:2})).length,2)
      if(writable){
        assert.equal((await call('pause',args)).paused,true)
        const {code}=keys[0]
        assert.deepEqual((await call('keyboard_code',{...args,code,pressed:true})).held,[code])
        assert.deepEqual((await call('get_status',args)).held,[code])
        assert.deepEqual((await call('keyboard_release_all',args)).held,[])
        const invalid=await rpc('tools/call',{name:'write_memory',arguments:{
          ...args,space:space[0],address:space[1],value:1,bytes:[2]}})
        assert.ok(invalid.isError)
        assert.match(invalid.content[0].text,/either value or bytes/)
        const [name,value]=(await call('list_registers',args))[0]
        assert.equal((await call('read_register',{...args,name})).value,value)
        assert.equal((await call('resume',args)).paused,false)
      }
    }
    console.log('MCP tools:',tools.length,writable?'writable':'read only')
  } else assert.equal((await post('initialize')).status,404)
  console.log('PASS plugin manager, SDUI, docking, instance isolation and MCP state')
} finally {
  await browser.close()
  for(const id of started)await fetch(url+'/api/instances/'+id,{method:'DELETE'})
}
