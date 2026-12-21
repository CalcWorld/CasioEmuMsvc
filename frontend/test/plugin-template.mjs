// Install the standalone CpuBadge template on a test server before running.
import {createRequire} from 'node:module'
import assert from 'node:assert/strict'
const {chromium}=createRequire(import.meta.url)('playwright')
const url=process.env.EMU_URL
const get=async path=>(await fetch(url+path)).json()
const model=(await get('/api/local/models')).models.find(m=>m.folder===process.argv[2])
assert.equal(model?.state,'off')
const badge=async()=>(await get('/api/plugins')).find(p=>p.id==='CpuBadge')
const original=await badge()
assert.ok(original?.schema)
const configure=async(enabled,settings)=>fetch(url+'/api/plugins/CpuBadge',{method:'PUT',
  headers:{Origin:url,'X-CasioEmu-Local-Manager':'1'},body:JSON.stringify({enabled,settings})})
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const page=await browser.newPage({locale:'en-US'})
const errors=[]
page.on('pageerror',e=>errors.push(e.message))
page.on('console',m=>{if(m.text().startsWith('DivKit '))errors.push(m.text())})
page.setDefaultTimeout(5000)
let started=false
try {
  for(const invalid of [{rate:0},{rate:1.5},{scale:3},{color:'red'},{prefix:false},{showCount:1},{extra:true}]){
    assert.equal((await configure(true,{...original.settings,...invalid})).status,400)
  }
  assert.equal((await configure(true,{...original.settings,prefix:'Before',showCount:true})).status,204)
  await page.route('**/api/startup',route=>route.fulfill({status:204}))
  await page.goto(url)
  await page.locator('nav').getByText('Plugins',{exact:true}).click()
  await page.locator('[data-plugin="CpuBadge"] .card-actions button').first().click()
  const dialog=page.locator('.plugin-manager dialog[open]')
  await dialog.getByRole('checkbox').uncheck()
  await dialog.getByRole('combobox').selectOption('blue')
  await dialog.getByRole('textbox').fill('Demo ')
  await dialog.getByLabel(/Refresh rate/).fill('4')
  await dialog.getByLabel(/Scale/).fill('1.5')
  await dialog.locator('button.primary').click()
  await dialog.waitFor({state:'hidden'})
  assert.deepEqual((await badge()).settings,{showCount:false,color:'blue',prefix:'Demo ',rate:4,scale:1.5})
  assert.ok((await fetch(url+'/api/local/launch',{method:'POST',body:model.id})).ok)
  started=true
  await page.goto(url+'/debugger/#?id='+model.id)
  await page.locator('#tab-plugin-CpuBadge').click()
  await page.locator('#panel-plugin-CpuBadge').getByText('Demo nX-U16',{exact:true}).waitFor()
  assert.deepEqual(errors,[])
  console.log('PASS independent SDK plugin, settings dialog, validation, instance configuration and DivKit')
} catch(error) {
  console.error(errors,(await page.locator('body').innerText()).slice(-300))
  throw error
} finally {
  await browser.close()
  if(started)await fetch(url+'/api/instances/'+model.id,{method:'DELETE'})
  assert.equal((await configure(original.enabled,original.settings)).status,204)
}
