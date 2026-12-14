import assert from 'node:assert/strict'
import {createRequire,stripTypeScriptTypes} from 'node:module'
import {readFile} from 'node:fs/promises'
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
try{
  const page=await browser.newPage()
  const source=await readFile(new URL('../packages/renderer/index.ts',import.meta.url),'utf8')
  const colors=await page.evaluate(async code=>{
    const {panelBackground}=await import(URL.createObjectURL(new Blob([code],{type:'text/javascript'})))
    async function sample(x,corner=''){
      const img=new Image()
      const svg=`<svg xmlns="http://www.w3.org/2000/svg" width="376" height="635" viewBox="0 0 376 635">
        <rect x="${x}" width="375" height="635" fill="#4d4d4d"/>${corner}</svg>`
      img.src='data:image/svg+xml,'+encodeURIComponent(svg)
      await img.decode()
      return panelBackground(img)
    }
    return Promise.all([sample(0.128906),sample(0),sample(4),
      sample(1,'<rect width="1" height="1" fill="red" opacity="0.5"/>')])
  },stripTypeScriptTypes(source))
  const grey='rgb(77, 77, 77)'
  assert.deepEqual(colors,[grey,grey,'rgb(0, 0, 0)','rgb(255, 0, 0)'])
  console.log('PASS fractional SVG edge, solid, transparent and translucent corners')
}finally{await browser.close()}
