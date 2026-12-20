import assert from 'node:assert/strict'
import { createRequire } from 'node:module'
const {chromium}=createRequire(import.meta.url)('playwright')
const url=process.env.EMU_URL
assert.ok(url,'Set EMU_URL to a local test server')
const get=async path=>(await fetch(url+path)).json()
const plugins=await get('/api/plugins')
const example=plugins.find(p=>p.id==='ExamplePlugin')
const mcp=plugins.find(p=>p.id==='MCP')
assert.ok(example?.enabled && mcp && !mcp.failure)
assert.equal((await fetch(url+'/api/plugins/MCP',{method:'PUT',body:'{}'})).status,403)
assert.equal((await fetch(url+'/api/plugins/MCP',{method:'PUT',
  headers:{Origin:url,'X-CasioEmu-Local-Manager':'1'},body:'{"enabled":true,"settings":{"readOnly":"no"}}'})).status,400)
const post=async(method,params={},id=1)=>fetch(url+'/mcp',{method:'POST',
  headers:{'content-type':'application/json',accept:'application/json, text/event-stream'},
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
async function pageAt(path){
  const page=await context.newPage()
  page.setDefaultTimeout(6000)
  page.on('pageerror',error=>errors.push(error.message))
  await page.route('**/api/startup',route=>route.fulfill({status:204}))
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
    const page=await pageAt('/debugger/#?id='+id)
    const tab=page.locator('#tab-plugin-ExamplePlugin')
    await tab.click()
    const panel=page.locator('#panel-plugin-ExamplePlugin')
    await panel.getByText(index===2?'#1':'#0',{exact:true}).waitFor()
    if(index===0){
      await panel.getByText('Refresh',{exact:true}).click()
      await panel.getByText('#1',{exact:true}).waitFor()
      await panel.locator('select').selectOption({index:1})
      await page.locator('.dock-picker select').first().selectOption('right')
      await page.waitForFunction(()=>document.querySelectorAll('.dock-picker').length===2)
      await panel.waitFor()
      const language=manager.locator('header select')
      const languages=await language.locator('option').evaluateAll(options=>options.map(o=>o.value))
      for(const id of languages){
        const dict=example.locales[id]
        assert.ok(dict?.name && dict.description && dict.register && dict.samples && dict['settings.hex'],id)
        await language.selectOption(id)
        await page.getByRole('tab',{name:dict.name,exact:true}).waitFor()
        await manager.locator('.plugin-manager article').getByText(dict.name,{exact:true}).waitFor()
        await manager.getByText(dict.description,{exact:true}).waitFor()
        await manager.locator('[data-plugin="ExamplePlugin"] .card-actions button').first().click()
        await manager.getByLabel(dict['settings.hex']).waitFor()
        await manager.keyboard.press('Escape')
        await panel.getByLabel(dict.register).waitFor()
        await panel.getByText(dict.samples,{exact:true}).waitFor()
        assert.equal(await page.locator('.dock-picker').count(),2)
        assert.ok(await panel.getByText('#1',{exact:true}).isVisible())
      }
      await language.selectOption('en_US')
    }
    await page.close()
  }
  assert.deepEqual(errors,[])
  if(mcp.running){
    assert.equal((await fetch(url+'/mcp')).status,405)
    assert.equal((await fetch(url+'/mcp',{method:'POST',headers:{Origin:'https://invalid.example'}})).status,403)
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
