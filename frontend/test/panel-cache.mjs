// Run against an idle native server. Supply local model folders as arguments.
import assert from 'node:assert/strict'
import { createHash } from 'node:crypto'
import { createRequire } from 'node:module'
const {chromium}=createRequire(import.meta.url)('playwright')
const base=process.env.EMU_URL||'http://127.0.0.1:8796'
const get=path=>fetch(base+path,{headers:{'Accept-Encoding':'identity'}})
const listing=await get('/api/local/models')
assert.equal(listing.headers.get('cache-control'),'no-store')
const {models}=await listing.json()

async function check(path,immutable) {
  const r=await get(path)
  assert.equal(r.status,200,path)
  assert.equal(r.headers.get('cache-control'),immutable?'private, max-age=31536000, immutable':'private, no-cache')
  const tag=r.headers.get('etag')
  const bytes=Buffer.from(await r.arrayBuffer())
  assert.equal(tag,'"'+createHash('sha256').update(bytes).digest('hex')+'"')
  for(const method of ['GET','HEAD']){
    const cached=await fetch(base+path,{method,headers:{'Accept-Encoding':'identity','If-None-Match':'"other", W/'+tag}})
    assert.equal(cached.status,304,path)
    assert.equal(cached.headers.get('etag'),tag)
    assert.equal((await cached.arrayBuffer()).byteLength,0)
  }
  return bytes
}
const html=await check('/emu/',false)
await check(html.toString().match(/src="([^"]+\.js)"/)[1],true)
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
try {
  const folders=process.argv.slice(2)
  assert.ok(folders.length,'Supply at least one model folder')
  for(const folder of folders){
    const m=models.find(x=>x.folder===folder)
    assert.equal(m?.state,'off',folder)
    const path='/api/local/models/'+m.id+'/panel'
    const asset=path+'?v='+m.panelRevision
    await check(asset,true)
    await check(path+'?v=stale',false)
    const ctx=await browser.newContext({locale:'en-US'})
    ctx.setDefaultTimeout(18000)
    // Gate fetch in JS: Playwright routing would disable the HTTP cache.
    await ctx.addInitScript(()=>{
      const original=window.fetch
      window.fetch=async (...args)=>{
        if(String(args[0]).includes('/api/startup')) return new Response(null,{status:204})
        if(location.pathname==='/emu/' && String(args[0]).endsWith('/api/local/launch'))
          await new Promise(resolve=>window.resumeLaunch=resolve)
        return original(...args)
      }
    })
    const launcher=await ctx.newPage()
    try {
      await launcher.goto(base)
      const card=launcher.locator('.cards article').filter({has:launcher.locator('img[src="'+asset+'"]')})
      await card.scrollIntoViewIfNeeded()
      await card.locator('img').evaluate(img=>img.decode())
      const aligned=await card.locator('img').evaluate((img,{board,panelSvg,source})=>{
        const box=img.parentElement.getBoundingClientRect(),image=img.getBoundingClientRect()
        const [x,y,w,h]=(panelSvg??board)?[0,0,img.naturalWidth,img.naturalHeight]:source
        const sx=image.width/img.naturalWidth,sy=image.height/img.naturalHeight
        return Math.abs(image.left+x*sx-box.left)<0.1 && Math.abs(image.top+y*sy-box.top)<0.1 &&
          Math.abs(w*sx-box.width)<0.1 && Math.abs(h*sy-box.height)<0.1 &&
          getComputedStyle(img.parentElement).overflow==='hidden'
      },m)
      assert.ok(aligned,folder+' thumbnail must show only the configured panel')
      const [popup]=await Promise.all([launcher.waitForEvent('popup'),card.locator('.launch-action').click()])
      await popup.waitForFunction(()=>window.resumeLaunch && document.querySelector('.machine img')?.naturalWidth && document.querySelector('.stage').style.backgroundColor)
      assert.equal(new URL(popup.url()).search,'')
      assert.equal(await popup.locator('.machine img:first-child').getAttribute('src'),asset)
      assert.equal(await popup.locator('.connection-message').isVisible(),true)
      assert.equal(await popup.locator('.lcd').count(),0)
      const transfer=await popup.evaluate(url=>performance.getEntriesByName(url)[0]?.transferSize,base+asset)
      assert.equal(transfer,0,'expected the launcher panel from browser cache')
      if(!(m.panelSvg??m.board)) assert.ok(await popup.locator('.machine canvas').evaluate(c=>c.getContext('2d').getImageData(0,0,c.width,c.height).data.some(v=>v)))
      await popup.evaluate(()=>window.resumeLaunch())
      await popup.waitForURL(base+'/emu/#?id='+m.id)
      await popup.locator('.keypad').waitFor()
      await popup.locator('.connection-message').waitFor({state:'hidden'})
      await popup.reload()
      await popup.locator('.keypad').waitFor()
      assert.equal(await popup.locator('.machine img:first-child').getAttribute('src'),asset)
      await launcher.evaluate(()=>performance.clearResourceTimings())
      await card.locator('.model-options').click()
      await card.locator('[data-editor-open]').click()
      await launcher.waitForURL(base+'/#?edit='+m.id)
      await launcher.locator('.editor-preview img[src="'+asset+'"]').waitFor({state:'attached'})
      const editorTransfer=await launcher.evaluate(url=>performance.getEntriesByName(url).reduce((bytes,r)=>bytes+r.transferSize,0),base+asset)
      assert.equal(editorTransfer,0,'expected editor to reuse the same image')
      await launcher.goBack()
      await launcher.waitForURL(base+'/')
      console.log('PASS',folder,'304, early panel, browser cache, first frame, reload and editor history')
    } finally {
      await ctx.close()
      await fetch(base+'/api/instances/'+m.id,{method:'DELETE'})
    }
  }
} finally {await browser.close()}
