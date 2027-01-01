// Real compiled WASM core and production WASM launcher, with a generated SVG
// model fixture (config.json, face.svg, zero.bin). No user models required.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {readFile} from 'node:fs/promises'
import {resolve,sep} from 'node:path'
import {encode,decode} from '@msgpack/msgpack'

const [modulePath,site,modelDir]=process.argv.slice(2)
assert(modulePath&&site&&modelDir,'Expected core.js, production WASM site, synthetic model folder')
const require=createRequire(import.meta.url)
const core=await require(resolve(modulePath))()
const {FS}=core
const files=await Promise.all(['config.json','face.svg','zero.bin'].map(async name=>({
  name,mimeType:'application/octet-stream',buffer:await readFile(resolve(modelDir,name))
})))
const command=(...args)=>decode(core.exchange(0,encode(['library',...args])))
function expectOk(value){
  assert(!value?.error,value?.error)
  return value
}
function expectInvalid(value){assert.equal(value?.status,400,JSON.stringify(value))}
function manifest(entries,folder='fixture-svg'){
  FS.writeFile('/tmp/import-files.json',JSON.stringify({folder,files:entries}))
  return command('fileManifest','')
}
const entries=files.map(file=>[file.name,file.buffer.length])
assert.deepEqual(expectOk(manifest(entries)),{folder:'fixture-svg',files:entries})
assert.equal(expectOk(manifest([...entries,...Array.from({length:125},(_,i)=>['extras/'+i,0])])).files.length,128)
for(const bad of [
  [...entries,['face.svg',0]],
  [...entries,...Array.from({length:126},(_,i)=>['extras/'+i,0])],
  [...entries,['a/b',0],['a//b',0]],
  [...entries,['../outside',0]],
  [...entries,['bad:name',0]],
  [...entries,['bad\\name',0]],
  [...entries,['bad',-1]],
  [...entries,['bad',0.5]],
  [['huge',256*1024*1024]],
])expectInvalid(manifest(bad))
expectInvalid(manifest(entries,'a'.repeat(65536)))
FS.mkdir('/test-import')
for(const file of files)FS.writeFile('/test-import/'+file.name,file.buffer)
expectOk(manifest(entries))
assert.equal(expectOk(command('validateFiles','/test-import')),true)
const inspect=()=>expectOk(decode(core.exchange(0,encode(['inspect','/test-import']))))
const original=inspect()
assert(original.board&&original.panelSvg)
const bin=FS.readFile('/test-import/config.bin')
const json=files[0].buffer
// Startup trusts existing binary cache (even malformed source JSON); explicit
// raw-file import must still validate every supplied model configuration.
FS.writeFile('/test-import/config.json','{')
assert.equal(inspect().name,original.name)
expectOk(manifest([['config.json',1],...entries.slice(1),['config.bin',bin.length]]))
expectInvalid(command('validateFiles','/test-import'))
FS.unlink('/test-import/config.json')
expectOk(manifest([...entries.slice(1),['config.bin',bin.length]]))
assert.equal(expectOk(command('validateFiles','/test-import')),true)
FS.writeFile('/test-import/config.json',json)
expectOk(manifest([...entries,['config.bin',bin.length]]))
assert.equal(expectOk(command('validateFiles','/test-import')),true)
FS.writeFile('/test-import/config.bin',new Uint8Array([...bin,0]))
expectOk(manifest([...entries,['config.bin',bin.length+1]]))
expectInvalid(command('validateFiles','/test-import'))
expectOk(manifest([...entries,['config.bin',bin.length]]))
expectInvalid(command('validateFiles','/test-import')) // declared size mismatch
FS.writeFile('/test-import/config.bin',bin)
expectOk(manifest([entries[0],entries[1]]))
expectInvalid(command('validateFiles','/test-import')) // ROM not in selected manifest
console.log('PASS real WASM shared manifest limits, duplicate/unsafe paths, resources, bin-first startup and strict imports')

const editor=()=>expectOk(command('editor','/test-import'))
const saveEditor=change=>{
  FS.writeFile('/tmp/editor.json',JSON.stringify(change))
  return command('save','/test-import')
}
const edit0=editor(), keys=['cycles_per_second','timer1_source_hz','timer_cycle_divisor','ice_timer_scheduling',
  'limit_spd','is_unpacked_nibbles','ti_dram_banks','port_b_input_mask','port_b_input_value','port_c_input_mask','port_c_input_value']
assert.deepEqual(edit0.knownExtraKeys,keys)
const configBefore=FS.readFile('/test-import/config.json'), binBefore=FS.readFile('/test-import/config.bin')
for(const extra of [[['custom','a'],['custom','b']],[['','bad']],[[' \t','bad']]]){
  const error=saveEditor({...edit0,extra})
  assert.equal(error.status,422)
  assert.equal(error.field,'extra')
  assert.deepEqual(FS.readFile('/test-import/config.json'),configBefore)
  assert.deepEqual(FS.readFile('/test-import/config.bin'),binBefore)
}
const arbitrary=[['custom-unknown','opaque']]
assert.deepEqual(expectOk(saveEditor({...edit0,extra:arbitrary})).extra,arbitrary)
assert.deepEqual(editor().extra,arbitrary)
assert.deepEqual(expectOk(saveEditor({reloadJson:true})).knownExtraKeys,keys)
FS.writeFile('/test-import/config.json',configBefore)
expectOk(saveEditor({reloadJson:true}))
assert.deepEqual(editor().extra,edit0.extra)
console.log('PASS real WASM editor core suggestions, arbitrary extras, atomic invalid rejection and explicit JSON reload')

const policy=expectOk(command('lcdPolicy'))
assert.deepEqual(policy.settings,{ghosting:false,fps:60})
assert.deepEqual(policy.rates,[15,30,60,90,120,144])
for(const fps of policy.rates){
  const settings={ghosting:true,fps}
  assert.deepEqual(expectOk(command('lcdSettings',JSON.stringify(settings))),settings)
}
for(const body of ['{"ghosting":false,"fps":0}','{"ghosting":false,"fps":17}',
  '{"ghosting":false,"fps":60.0}','{"ghosting":1,"fps":60}',
  '{"ghosting":false,"fps":60,"extra":true}','{','null'])expectInvalid(command('lcdSettings',body))
assert.equal(command('lcdSettings',' '.repeat(policy.maxBytes)+'{}').status,413)
console.log('PASS real WASM authoritative LCD policy/validation (including JSON numeric type and request size)')

const {chromium}=require(process.env.PLAYWRIGHT||'playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
try{
  const context=await browser.newContext({locale:'en-US'})
  const url='http://localhost/standalone/'
  await context.route(url+'**',route=>{
    const file=resolve(site,decodeURIComponent(new URL(route.request().url()).pathname.slice('/standalone/'.length))||'index.html')
    assert(file.startsWith(resolve(site)+sep))
    return route.fulfill({path:file})
  })
  // Trace replies from the real worker, not a replacement implementation.
  await context.addInitScript(()=>{
    if(!location.hash.includes('id=')&&!sessionStorage.getItem('lcdQA')){
      localStorage.setItem('wasm.lcd','{"ghosting":true,"fps":0}')
      sessionStorage.setItem('lcdQA','1')
    }
    const NativeWorker=Worker
    window.__lcdReplies=[]
    window.Worker=class extends NativeWorker {
      constructor(...args){
        super(...args)
        this.settings=new Map()
        this.addEventListener('message',({data})=>{
          if(this.settings.has(data.id)){
            window.__lcdReplies.push({body:this.settings.get(data.id),result:data.result,status:data.status})
            this.settings.delete(data.id)
          }
        })
      }
      postMessage(data,...args){
        if(data.op==='settings')this.settings.set(data.id,data.args[0])
        return super.postMessage(data,...args)
      }
    }
    document.addEventListener('change',event=>{
      if(event.target instanceof HTMLInputElement&&event.target.type==='file')
        window.__selectedFiles=[...event.target.files].map(file=>file.name)
    },true)
  })
  context.setDefaultTimeout(12000)
  const page=await context.newPage()
  await page.goto(url)
  const startup=page.locator('.startup-dialog[open]')
  await startup.locator('input[type=checkbox]').check()
  await startup.locator('button[autofocus]').click()
  const pick=async(name,payload)=>{
    await page.locator('button.package-picker:enabled').click()
    const menu=page.locator('button.package-picker[aria-expanded=true] + .model-menu')
    const [picker]=await Promise.all([page.waitForEvent('filechooser'),menu.getByRole('button',{name,exact:true}).click()])
    await picker.setFiles(payload)
  }
  const toast=page.locator('.operation-toast [role=alert]')
  async function failed(payload){
    await pick('Import model files',payload)
    await toast.filter({hasText:'Import failed'}).waitFor()
    await page.locator('button.package-picker:enabled').waitFor()
    assert.equal(await page.locator('article').count(),0)
    await page.locator('.operation-toast button').click()
  }
  // Both copies are individually valid SVGs, so rejection proves duplicate
  // selection checking rather than an accidental parse error.
  await failed([...files,{...files[1],buffer:Buffer.from(files[1].buffer.toString().replace('#283343','#1448ac'))}])
  assert.equal(await page.evaluate(()=>window.__selectedFiles.filter(name=>name==='face.svg').length),2)
  await failed([...files,...Array.from({length:126},(_,i)=>({name:'extra'+i,mimeType:'text/plain',buffer:Buffer.alloc(0)}))])
  assert.equal(await page.evaluate(()=>window.__selectedFiles.length),129)
  assert.deepEqual(await page.evaluate(async()=> (await indexedDB.databases()).map(db=>db.name).filter(name=>name.startsWith('/library/'))),[])
  const cards=page.locator('article'),card=cards.first()
  await pick('Import model files',files)
  await card.waitFor()
  assert.equal(await cards.count(),1)
  await pick('Import model folder',resolve(modelDir))
  await cards.nth(1).waitFor()
  await page.reload()
  await cards.nth(1).waitFor()
  assert.equal(await cards.count(),2)
  console.log('PASS production WASM file pickers reject duplicate/129 files with no publication; valid files and folder persist')

  const settings=page.locator('.settings')
  const fps=settings.locator('select[name=lcdFps]')
  const openSettings=async()=>{
    await page.locator('nav button').last().click()
    await settings.locator('select[name=lcdFps]:enabled').waitFor()
  }
  await openSettings()
  assert.equal(await fps.inputValue(),'60')
  assert.equal(await settings.locator('[name=lcdGhosting]').isChecked(),false)
  assert.equal(await page.evaluate(()=>localStorage.getItem('wasm.lcd')),null)
  assert.deepEqual(await fps.locator('option').evaluateAll(items=>items.map(item=>Number(item.value))),policy.rates)
  async function selectRate(rate){
    await fps.selectOption(String(rate))
    await page.waitForFunction(rate=>JSON.parse(localStorage.getItem('wasm.lcd'))?.fps===rate,rate)
    await settings.locator('select[name=lcdFps]:enabled').waitFor()
  }
  await selectRate(144)
  await fps.evaluate(select=>{
    const invalid=new Option('Invalid','17')
    invalid._value=17
    select.add(invalid)
  })
  await fps.selectOption('17')
  await toast.filter({hasText:'Could not load or save LCD settings'}).waitFor()
  assert.equal(await fps.inputValue(),'144')
  assert.equal(await page.evaluate(()=>JSON.parse(localStorage.getItem('wasm.lcd')).fps),144)
  await page.locator('.operation-toast button').click()
  await page.locator('nav button').nth(1).click()
  const popup=page.waitForEvent('popup')
  await card.getByRole('button',{name:'Launch',exact:true}).click()
  const device=await popup
  await device.locator('.key').first().waitFor({state:'attached'})
  await openSettings()
  await selectRate(30)
  await device.waitForFunction(()=>window.__lcdReplies.some(reply=>reply.result?.fps===30))
  await page.evaluate(()=>localStorage.setItem('wasm.lcd','{"ghosting":false,"fps":0}'))
  await device.waitForFunction(()=>window.__lcdReplies.some(reply=>reply.status===400&&JSON.parse(reply.body).fps===0))
  await selectRate(90)
  await device.waitForFunction(()=>window.__lcdReplies.some(reply=>reply.result?.fps===90))
  await page.locator('nav button').nth(1).click()
  await Promise.all([device.waitForEvent('close'),card.getByRole('button',{name:'Stop',exact:true}).click()])
  await page.reload()
  await openSettings()
  assert.equal(await fps.inputValue(),'90')
  console.log('PASS production WASM invalid saved LCD settings cleared, invalid PUT rolled back, live worker updates and reload persisted')
}finally{await browser.close()}
