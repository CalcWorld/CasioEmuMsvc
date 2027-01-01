// Run against a production Vite build with Playwright/Chromium installed:
// node frontend/test/launcher-startup-mobile.mjs <dist>
// A synthetic Android message adapter delays only the startup results. The
// actual Vue app, router, dialogs, focus and pointer hit-testing run in Chromium.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {readFile} from 'node:fs/promises'
import {resolve,extname,sep} from 'node:path'
const {chromium}=createRequire(import.meta.url)(process.env.PLAYWRIGHT||'playwright')
const dist=resolve(process.argv[2]||'frontend/dist')
const origin='https://appassets.androidplatform.net'
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
try {
  for(const scenario of ['locale','late-update','open-update','late-license','open-licenses','disabled-update','close-loading','missing-instance','import-menu','editor-viewport']){
    const context=await browser.newContext({locale:'en-US',viewport:{width:390,height:844}})
    await context.route('**/*',async route=>{
      const url=new URL(route.request().url())
      assert.equal(url.origin,origin)
      const file=resolve(dist,'.'+(url.pathname==='/'?'/index.html':url.pathname))
      assert.ok(file.startsWith(dist+sep))
      const contentType={'.html':'text/html','.js':'text/javascript','.css':'text/css',
        '.ico':'image/x-icon'}[extname(file)]||'application/octet-stream'
      try{await route.fulfill({contentType,body:await readFile(file)})}
      catch{await route.fulfill({status:404,body:''})}
    })
    await context.addInitScript(scenario=>{
      const startup={notice:'Synthetic license notice',licenses:'Synthetic full licenses',tag:'fixture',commit:'fixture'}
      const update={tag:'synthetic-release',title:'Synthetic newer release',notes:'Synthetic release notes',url:'https://example.invalid/'}
      const waiting=new Map(),outgoing=new Map()
      const state={startup:false,update:false,received:[],launches:0,stops:0,picks:0,exports:0,locales:[],serviceId:1}
      const localeRequests=new Set()
      if(scenario==='close-loading')localStorage.setItem('casioemu.stopOnClose','true')
      const host=window.casioAndroid={onmessage:null,postMessage(raw){
        if(typeof raw!=='string'||!raw.startsWith('{'))return
        const m=JSON.parse(raw)
        if(m.type==='request'){
          switch(m.path){
            case '/api/settings/locale':
              if(m.method!=='PUT'||m.length!==5)return reply(m.id,400)
              localeRequests.add(m.id)
              return emit({type:'ack',id:m.id})
            case '/api/startup':
              if(scenario==='late-license')return hold(m.id,'startup',startup)
              return reply(m.id,200,startup)
            case '/api/startup/update':return hold(m.id,'update',update)
            case '/api/local/models':return reply(m.id,200,{serviceId:state.serviceId,models:scenario==='missing-instance'?[]:[
              {id:scenario==='editor-viewport'?'1000':'fixture',name:'fixture',folder:'fixture',family:'ClassWiz',state:'off',face:[0,0,20,40],source:[0,0,20,40]}
            ],selected:'',modelTransfer:true,onlineModels:scenario==='locale'},'catalog-'+state.serviceId)
            case '/api/online/status':return reply(m.id,200,{signedIn:false,address:'https://fixture.invalid',serviceId:state.serviceId},'online-'+state.serviceId)
            case '/api/local/launch':
              state.launches++
              if(scenario==='close-loading')return hold(m.id,'launch',{})
              return reply(m.id,204)
            case '/api/instances/fixture':state.stops++;return reply(m.id,204)
            case '/api/local/editor/1000':return reply(m.id,200,{panelRevision:'fixture',revision:'fixture',folder:'fixture',board:false,panelSvg:false,
              boardSource:false,boardPath:'',hasJson:false,knownExtraKeys:['cycles_per_second'],extra:[],
              general:{name:'fixture',hardware:5,interfacePath:'fixture.png',romPath:'fixture.rom',flashPath:'',csrMask:0,pdValue:0,
                real:false,sampleRom:false,newScreen:false,legacyKo:false,ink:[0,0,0]},keys:[],sprites:[],status:[],defs:'',hardwareOptions:[[5,'fixture']]})
            case '/api/desktop/actions':return reply(m.id,200,['native-files'])
            case '/api/settings/lcd':return reply(m.id,200,{fps:30,ghosting:false})
            case '/api/settings/lcd/rates':return reply(m.id,200,[15,30,60,90,120,144])
            case '/api/instances':return reply(m.id,200,{instances:[]})
            default:return reply(m.id,404)
          }
        }
        if(m.type==='upload' && localeRequests.delete(m.id)){
          state.locales.push(atob(m.payload))
          return reply(m.id,204)
        }
        if(m.type==='file-pick'){state.picks++;return reply(m.id,204)}
        if(m.type==='file-export'){state.exports++;return reply(m.id,204)}
        if(m.type==='pull'){
          const data=outgoing.get(m.id)
          if(!data)throw Error('Unknown response')
          outgoing.delete(m.id)
          emit({type:'chunk',id:m.id,payload:btoa(String.fromCharCode(...data.bytes))},data.kind)
        }
        if(m.type==='cancel'){outgoing.delete(m.id);waiting.delete(m.id)}
      }}
      function emit(data,kind){setTimeout(()=>{
        host.onmessage?.({data:JSON.stringify(data)})
        // Publish the checkpoint after processing the actual bridge reply.
        if(kind)setTimeout(()=>state.received.push(kind),0)
      },0)}
      function reply(id,status,data,kind){
        const bytes=data===undefined?new Uint8Array():new TextEncoder().encode(JSON.stringify(data))
        if(bytes.length)outgoing.set(id,{bytes,kind})
        emit({type:'reply',id,status,length:bytes.length,headers:{'Content-Type':'application/json'}})
      }
      function hold(id,kind,data){waiting.set(id,{kind,data});state[kind]=true}
      window.__startupQA={state,deliver(kind){
        const found=[...waiting].find(([,value])=>value.kind===kind)
        if(!found)throw Error('Expected pending '+kind)
        const [id,value]=found;waiting.delete(id);reply(id,200,value.data,kind)
      }}
    },scenario)
    const page=await context.newPage()
    page.setDefaultTimeout(6000)
    const errors=[];page.on('pageerror',error=>errors.push(error.message))
    await page.goto(origin+'/')
    const dialog=page.locator('.startup-dialog[open]')
    const expected=name=>dialog.getByRole('heading',{name,exact:true}).waitFor()
    const close=()=>dialog.locator('button[autofocus]').click()
    const noDialog=()=>dialog.waitFor({state:'hidden'})
    const pending=kind=>page.waitForFunction(kind=>window.__startupQA.state[kind],kind)
    const deliver=async kind=>{
      await page.evaluate(kind=>window.__startupQA.deliver(kind),kind)
      await page.waitForFunction(kind=>window.__startupQA.state.received.includes(kind),kind)
    }
    const enter=async()=>{
      await page.evaluate(()=>window.dispatchEvent(new CustomEvent('emu-shortcut',{detail:'/emu/#?id=fixture'})))
      await page.waitForURL('**/emu/**')
      assert.equal(await page.locator('.launcher').isVisible(),false)
    }
    const returnHome=async()=>{
      const back=page.locator('.device-bar button').first()
      await back.waitFor()
      assert.equal(await page.locator('dialog[open]').count(),0,'a hidden launcher owns an open modal')
      await back.focus()
      assert.equal(await back.evaluate(element=>element===document.activeElement),true)
      await back.click()
      await page.waitForURL(origin+'/')
    }
    if(scenario==='late-license')await pending('startup')
    else {
      await expected('Licenses');await pending('update')
      if(scenario==='open-licenses'){
        await dialog.getByRole('checkbox').check()
        await dialog.getByRole('button',{name:'View licenses'}).click()
        assert.equal(await dialog.locator('pre').textContent(),'Synthetic full licenses')
      }else{
        if(scenario==='disabled-update')await page.evaluate(()=>{
          const key='casioemu.checkUpdates'
          localStorage.setItem(key,'false');window.dispatchEvent(new StorageEvent('storage',{key,newValue:'false'}))
        })
        await close();await noDialog()
      }
    }
    if(scenario==='locale'){
      await page.waitForFunction(()=>window.__startupQA.state.locales.length>0)
      await page.locator('nav button').last().click()
      const fps=page.locator('select[name=lcdFps]:enabled')
      await fps.waitFor()
      assert.deepEqual(await fps.locator('option').evaluateAll(items=>items.map(item=>Number(item.value))),[15,30,60,90,120,144])
      assert.equal(await fps.inputValue(),'30')
      await page.locator('select[name=language]').selectOption('zh_CN')
      await page.waitForFunction(()=>window.__startupQA.state.locales.length>1)
      assert.deepEqual(await page.evaluate(()=>window.__startupQA.state.locales),['en_US','zh_CN'])
      await page.evaluate(()=>window.__startupQA.state.serviceId++)
      await page.waitForFunction(()=>window.__startupQA.state.locales.length>2)
      await page.waitForFunction(()=>window.__startupQA.state.received.filter(k=>k==='catalog-2').length>=2)
      assert.deepEqual(await page.evaluate(()=>window.__startupQA.state.locales),['en_US','zh_CN','zh_CN'])
      await page.locator('nav button').filter({hasText:'在线机型'}).click()
      await page.waitForFunction(()=>window.__startupQA.state.received.includes('online-2'))
      // Stay on the signed-out tab during a service restart. The periodic
      // status read must identify the new native locale without a login.
      await page.evaluate(()=>window.__startupQA.state.serviceId++)
      await page.waitForFunction(()=>window.__startupQA.state.locales.length===4)
      await page.waitForFunction(()=>window.__startupQA.state.received.filter(k=>k==='online-3').length>=2)
      assert.deepEqual(await page.evaluate(()=>window.__startupQA.state.locales),['en_US','zh_CN','zh_CN','zh_CN'])
      assert.equal((await page.locator('nav button.chosen').textContent()).trim(),'在线机型')
    }else if(scenario==='editor-viewport'){
      const viewport=page.locator('meta[name="viewport"]')
      const original=await viewport.getAttribute('content')
      assert(original.includes('interactive-widget=resizes-visual'))
      const home=original+', maximum-scale=2'
      await viewport.evaluate((el,value)=>el.content=value,home)
      const expected=home.replace('resizes-visual','resizes-content')
      const expectViewport=content=>page.waitForFunction(value=>document.querySelector('meta[name="viewport"]')?.content===value,content)
      const card=page.locator('article').first()
      await card.locator('.model-options').click()
      await card.locator('[data-editor-open]').click()
      const editor=page.locator('.model-editor')
      await editor.getByText('Extra parameters',{exact:true}).waitFor()
      assert.equal(await viewport.getAttribute('content'),expected)
      const field=editor.locator('input[type=text]').first()
      await field.focus()
      assert.equal(await field.evaluate(el=>document.activeElement===el),true)
      // Android launches from a shortcut in the same retained launcher.
      // The mounted editor becomes hidden, and must stop owning the meta tag.
      await page.evaluate(()=>{
        window.__viewportEditor=document.querySelector('.model-editor')
        window.dispatchEvent(new CustomEvent('emu-shortcut',{detail:'/emu/#?id=1000'}))
      })
      await page.waitForURL('**/emu/**')
      await editor.waitFor({state:'hidden'})
      await expectViewport(home)
      assert.equal(await field.evaluate(el=>document.activeElement===el),false)
      assert.equal(await page.evaluate(()=>window.__viewportEditor===document.querySelector('.model-editor')),true)
      await returnHome()
      await editor.waitFor()
      await expectViewport(expected)
      assert.equal(await page.evaluate(()=>window.__viewportEditor===document.querySelector('.model-editor')),true)
      await editor.locator('.editor-back').click()
      await page.locator('.launcher').waitFor()
      await expectViewport(home)
      assert.equal(await editor.count(),0)
    }else if(scenario==='import-menu'){
      // Mirror the Android instrumentation click helper (actual enabled
      // Vue handlers); the dropdown alone must never invoke the OS picker.
      const count=()=>page.evaluate(()=>window.__startupQA.state.picks)
      const cards=page.locator('article .folder')
      await cards.first().waitFor()
      const before=await cards.count()
      for(let i=0;i<2;i++){
        await page.locator('button.package-picker:enabled').evaluate(b=>b.click())
        const menu=page.locator('button.package-picker[aria-expanded=true] + .model-menu')
        const choice=menu.locator(':scope > button:first-child')
        assert.equal(await choice.textContent(),'Import package')
        assert.deepEqual(await menu.locator('button').allTextContents(),
          ['Import package','Import model folder','Import model files'])
        assert.equal(await count(),i,'Opening the import menu must not open a native file picker')
        await choice.evaluate(b=>{if(b.disabled)throw Error('Disabled package action');b.click()})
        await page.waitForFunction(expected=>window.__startupQA.state.picks===expected,i+1)
        await page.locator('button.package-picker[aria-expanded=false]:enabled').waitFor()
        assert.equal(await page.locator('.package-form').count(),0)
        assert.equal(await cards.count(),before)
      }
      // A delete confirmation shares the export CSS class. The Android
      // roundtrip must select the actual package form, not its first match.
      await page.locator('article .model-options').evaluate(b=>b.click())
      await page.locator('.model-menu > button:nth-child(2)').evaluate(b=>b.click())
      const exporter=page.locator('dialog[aria-labelledby=export-title][open]')
      await exporter.waitFor()
      assert.equal(await page.locator('.export-dialog').count(),2)
      assert.equal(await page.locator('dialog[aria-labelledby=delete-title]').isVisible(),false)
      assert.equal(await page.locator('.export-dialog button[type=submit]').first().isDisabled(),true)
      await exporter.locator('input[type=password]').fill('fixture-only')
      await exporter.locator('button[type=submit]:enabled').evaluate(b=>b.click())
      await page.waitForFunction(()=>window.__startupQA.state.exports===1)
      await exporter.waitFor({state:'hidden'})
    }else if(scenario==='missing-instance'){
      await page.evaluate(()=>window.dispatchEvent(new CustomEvent('emu-shortcut',{detail:'/emu/#?id=missing'})))
      await page.waitForURL(origin+'/')
      assert.equal(await page.evaluate(()=>window.__startupQA.state.launches),0)
    }else if(scenario==='close-loading'){
      await enter();await pending('launch')
      const back=page.locator('.device-bar button').first()
      const confirm=page.locator('.close-dialog[open]')
      await back.click()
      await confirm.locator('button[autofocus]').click()
      await back.click()
      await confirm.locator('.primary').click()
      assert.equal(await page.evaluate(()=>window.__startupQA.state.stops),0)
      await deliver('launch')
      await page.waitForURL(origin+'/')
      assert.equal(await page.evaluate(()=>window.__startupQA.state.stops),1)
    }else if(scenario==='disabled-update'){
      await deliver('update')
      assert.equal(await dialog.count(),0)
      await enter();await returnHome();assert.equal(await dialog.count(),0)
    }else{
      if(scenario==='open-update'){await deliver('update');await expected('Update available')}
      await enter()
      if(scenario==='late-license'){await deliver('startup');await pending('update')}
      if(scenario!=='open-update')await deliver('update')
      await returnHome()
      if(scenario==='late-license'||scenario==='open-licenses'){
        await expected('Licenses')
        if(scenario==='late-license'){
          assert.equal(await dialog.locator('pre').textContent(),'Synthetic license notice')
          await dialog.getByRole('checkbox').check()
        }else{
          assert.equal(await dialog.locator('pre').textContent(),'Synthetic full licenses')
          assert.equal(await dialog.getByRole('checkbox').isChecked(),true)
        }
        await close()
        // HTMLDialogElement.close dispatches its close event asynchronously.
        await page.waitForFunction(()=>Boolean(localStorage.getItem('casioemu.startup.license.day')))
      }
      await expected('Update available')
      assert.equal(await dialog.locator('pre').textContent(),'Synthetic release notes')
      await dialog.getByRole('button',{name:"Don't remind me again today"}).click()
      await noDialog()
      assert.equal(await page.evaluate(()=>JSON.parse(localStorage.getItem('casioemu.startup.upstream-dismissal.v1')).tag),'synthetic-release')
      // Routing again cannot replay a notice the user has actually dismissed.
      await enter();await returnHome();assert.equal(await dialog.count(),0)
    }
    assert.deepEqual(errors,[])
    await context.close()
    console.log('PASS startup notices on retained Android launcher:',scenario)
  }
}finally{await browser.close()}
