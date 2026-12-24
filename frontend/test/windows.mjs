import assert from 'node:assert/strict'
import { test } from 'node:test'
import { popupRect, fitPanel, emulatorPopupFeatures } from '../packages/app/windows.ts'

const screen = {left:0,top:0,width:1440,height:900}
const host = {left:100,top:30,width:460,height:800}

test('debugger opens beside emulator and respects negative monitor origins',()=>{
  assert.deepEqual(popupRect(host,{...screen,width:1920,height:1080}),{left:570,top:30,width:1100,height:850})
  assert.deepEqual(popupRect(host,screen),{left:570,top:0,width:854,height:810})
  const left = popupRect({...host,left:-500},{...screen,left:-1440})
  assert.equal(left.left+left.width+16,-510)
})

test('narrow side space shrinks the debugger, wide hosts use vertical space',()=>{
  const side = popupRect({...host,left:400,width:640},screen)
  assert.equal(side.left+side.width+16,1440)
  const below = popupRect({...host,width:1250,height:400},screen)
  assert.equal(below.top,440)
  assert.equal(below.top+below.height+90,900)
})

test('floating panel stays reachable after rotation and unfolding',()=>{
  const folded = fitPanel(host,320,480,true)
  assert.deepEqual(folded,{left:0,top:30,width:320,height:480})
  assert.equal(fitPanel(folded,320,480,false).top,0)
})

test('emulator popup keeps the skin ratio within height and width limits',()=>{
  assert.equal(emulatorPopupFeatures({width:750,height:1270},{availWidth:1463,availHeight:875},true),'popup,width=517,height=875,left=0,top=0')
  assert.equal(emulatorPopupFeatures({width:750,height:1270},{availWidth:1920,availHeight:1080}),'popup,width=526,height=890,left=0,top=0')
  assert.equal(emulatorPopupFeatures({width:200,height:100},{availWidth:375,availHeight:900}),'popup,width=374,height=187,left=0,top=0')
  assert.equal(emulatorPopupFeatures({width:80,height:144},{availWidth:375,availHeight:190}),'popup,width=56,height=100,left=0,top=0')
})
