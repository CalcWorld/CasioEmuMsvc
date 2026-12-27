// Full Vue/real native worker regression using the desktop bridge harness,
// without requiring a Windows or GTK UI session. Supply generated fixtures.
import assert from 'node:assert/strict'
import {spawn} from 'node:child_process'
import {createRequire} from 'node:module'
import {createInterface} from 'node:readline'
import {once} from 'node:events'
import {createServer} from 'node:net'
import {mkdir,mkdtemp,readFile,rm,stat,writeFile} from 'node:fs/promises'
import {tmpdir} from 'node:os'
import {join,resolve} from 'node:path'
import {decode} from '@msgpack/msgpack'
import {setTimeout as delay} from 'node:timers/promises'
const {chromium}=createRequire(import.meta.url)('playwright')
const [harness,worker,models,webroot]=process.argv.slice(2)
assert.ok(webroot,'usage: node desktop-ipc.mjs ipc-harness pure-server models webroot')
const base='https://casioemu.invalid'
// Prove the desktop runtime/worker don't need the legacy port.
const existing=createServer()
await new Promise((resolve,reject)=>existing.listen(8796,'127.0.0.1',resolve).once('error',reject))
const guest=await mkdtemp(join(tmpdir(),'casioemu-ipc-host-'))
await mkdir(join(guest,'config','plugins'),{recursive:true})
await writeFile(join(guest,'config','plugins','MCP.json'),JSON.stringify({enabled:true,settings:{readOnly:true}}))
const host=spawn(resolve(harness),[resolve(worker),resolve(models),resolve(webroot)],{cwd:guest,stdio:['pipe','pipe','inherit']})
const ended=once(host,'exit')
const byPage=new Map(), windows=new Map(), resources=new Map()
let id=0, numeric=0, sockets=0, first=false, initial, changed=false, requestCount=0, chunks=0
const pageErrors=[], resourcePaths=new Set()
const send=value=>host.stdin.write(JSON.stringify(value)+'\n')
const lines=createInterface({input:host.stdout})
const ready=once(lines,'line')
lines.on('line',line=>{
  const data=JSON.parse(line)
  if(data.error)pageErrors.push(data.error)
  if(data.request){
    resources.get(data.request)?.(data)
    resources.delete(data.request)
  }
  if(data.message){
    if(data.message.type==='chunk')chunks++
    if(data.message.type==='packet'){
      const packet=decode(Buffer.from(data.message.payload,'base64'))
      if(packet[0]==='frame'){
        first=true
        const lcd=Buffer.from(packet[3]).toString('hex')
        initial??=lcd
        if(packet[5].includes(0x11)&&lcd!==initial)changed=true
      }
    }
    const page=windows.get(data.window)
    page?.evaluate(msg=>window.acceptFromNative?.(msg),data.message).catch(()=>{})
  }
})
const wait=async(check,what)=>{
  for(let i=0;i<150;i++){
    if(await check())return
    await delay(50)
  }
  throw Error(what)
}
let browser
try{
  const [hello]=await ready
  assert.ok(JSON.parse(hello).ready)
  browser=await chromium.launch({executablePath:process.env.CHROMIUM,noSandbox:true})
  const context=await browser.newContext({locale:'en-US',viewport:{width:1360,height:760}})
  context.on('page',page=>{
    const key=String(++numeric)
    byPage.set(page,key)
    windows.set(key,page)
    page.on('close',()=>{windows.delete(key);send({window:key,close:true})})
    page.on('pageerror',error=>pageErrors.push(error.message))
    page.on('websocket',()=>sockets++)
  })
  await context.exposeBinding('sendToNative',({page},message)=>{
    requestCount++
    send({window:byPage.get(page),message})
  })
  const inject=()=>{
    if(location.origin!=='https://casioemu.invalid')return
    let callback
    const events=[]
    window.acceptFromNative=data=>callback?callback({data}):events.push(data)
    if(!window.chrome)Object.defineProperty(window,'chrome',{value:{},configurable:true})
    Object.defineProperty(window.chrome,'webview',{configurable:true,value:{
      postMessage:value=>void window.sendToNative(value),
      addEventListener:(type,receive)=>{
        callback=receive
        for(const data of events.splice(0))receive({data})
      }
    }})
    localStorage.setItem('casioemu.checkUpdates','false')
  }
  await context.route(base+'/**',route=>{
    const url=new URL(route.request().url())
    if(url.pathname.startsWith('/api/')&&!url.pathname.endsWith('/panel'))
      throw Error('Application tried HTTP instead of IPC: '+url.pathname)
    resourcePaths.add(url.pathname)
    return new Promise(resolve=>{
      const request=++id
      resources.set(request,async reply=>{
        let body=Buffer.from(reply.binary.bytes)
        if((reply.headers['Content-Type']??'').startsWith('text/html')){
          // Install the browser double before the application's first script,
          // including the popup's initial navigation (no frame exists yet).
          body=Buffer.from(body.toString().replace('<head>','<head><script>('+inject.toString()+')()</script>'))
        }
        await route.fulfill({status:reply.status,headers:reply.headers,body})
        resolve()
      })
      send({window:'resources',request,resource:url.pathname+url.search})
    })
  })
  const launcher=await context.newPage()
  await launcher.goto(base+'/')
  await launcher.locator('.folder').first().waitFor()
  for(let i=0;i<2&&await launcher.locator('dialog[open]').count();i++)await launcher.keyboard.press('Escape')
  const card=launcher.locator('article').filter({has:launcher.locator('.folder').getByText('fixture-browser',{exact:true})})
  const opened=context.waitForEvent('page')
  await card.locator('.primary').click()
  const device=await opened
  await device.locator('.lcd').waitFor()
  await wait(()=>first,'did not receive the real worker first frame')
  await device.keyboard.down('1')
  await wait(()=>changed,'held key did not change the synthetic LCD')
  await device.keyboard.up('1')
  await card.locator('.model-options').click()
  await card.getByRole('button',{name:'Export',exact:true}).click()
  const downloaded=launcher.waitForEvent('download')
  await launcher.locator('dialog[aria-labelledby=export-title][open] button[type=submit]').click()
  const packagePath=await (await downloaded).path()
  assert.ok((await stat(packagePath)).size>48*1024,'expected more than one native export chunk')
  await launcher.locator('button.package-picker').click()
  const [picker]=await Promise.all([
    launcher.waitForEvent('filechooser'),
    launcher.locator('button.package-picker[aria-expanded=true] + .model-menu').getByRole('button',{name:'Import package',exact:true}).click()
  ])
  await picker.setFiles({name:'ipc-roundtrip.package',mimeType:'application/octet-stream',buffer:await readFile(packagePath)})
  await launcher.locator('.operation-toast.success').waitFor()

  // MCP cannot bind its default port. Recover on a free port without replacing the worker.
  const reserve=createServer()
  await new Promise((resolve,reject)=>reserve.listen(0,'127.0.0.1',resolve).once('error',reject))
  const port=reserve.address().port
  await new Promise(resolve=>reserve.close(resolve))
  await launcher.locator('nav').getByText('Plugins',{exact:true}).click()
  const plugin=launcher.locator('[data-plugin="MCP"]')
  await plugin.getByRole('alert').waitFor()
  await plugin.getByRole('button',{name:'Settings',exact:true}).click()
  await launcher.locator('dialog[aria-labelledby="plugin-settings-title"] input[type=number]').fill(String(port))
  await launcher.locator('dialog[aria-labelledby="plugin-settings-title"] button.primary').click()
  const reload=launcher.locator('dialog[aria-labelledby="plugin-restart-title"]')
  await reload.locator('button.primary').click()
  await reload.waitFor({state:'hidden'})
  const mcp=await fetch('http://127.0.0.1:'+port+'/mcp',{
    method:'POST',headers:{'Content-Type':'application/json'},
    body:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/list'})
  })
  assert.equal(mcp.status,200)
  const tools=(await mcp.json()).result.tools
  assert.ok(tools.length>0 && tools.every(tool=>tool.annotations.readOnlyHint))
  assert.ok(await device.locator('.lcd').isVisible())
  await launcher.locator('nav').getByText(/Local Models/i).click()
  await card.locator('.model-options').click()
  await card.locator('[data-editor-open]').click()
  await launcher.locator('input:visible').first().waitFor()
  assert.ok([...resourcePaths].some(path=>path.startsWith('/api/')&&path.endsWith('/panel')))
  assert.ok([...resourcePaths].some(path=>path.includes('/assets/ModelEditor-')&&path.endsWith('.js')))
  assert.ok(requestCount>6 && chunks>1)
  assert.equal(sockets,0)
  assert.deepEqual(pageErrors,[])
  console.log('PASS native IPC SDK, occupied 8796, no API HTTP/WS, resource/editor chunks, binary transfer, independent read-only MCP and real key/LCD')
}finally{
  await browser?.close()
  host.stdin.end()
  existing.close()
  const [exit]=await ended
  await rm(guest,{recursive:true,force:true})
  assert.equal(exit,0)
}
