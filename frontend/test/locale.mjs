import { test } from 'node:test'
import assert from 'node:assert/strict'
import { readdirSync, readFileSync } from 'node:fs'
import { parseLocale, matchLocale } from '../packages/app/locale.ts'

test('every native locale contains all UI strings used by the web app',()=>{
  const dir = new URL('../../CasioEmuMsvc/locales/',import.meta.url)
  const app = new URL('../packages/app/',import.meta.url)
  const keys = new Set(['Localization.LanguageName','BitmapViewer.Width','BitmapViewer.PixelSize','BitmapViewer.BitOffset'])
  for (const file of readdirSync(app).filter(name=>name.endsWith('.vue'))) {
    const source = readFileSync(new URL(file,app),'utf8')
    assert.doesNotMatch(source, /\saria-label="[^"]*\p{Script=Han}/u, file+' has an untranslated accessible name')
    for (const [,key] of source.matchAll(/'([A-Z]\w*\.\w+)'/g)) keys.add(key)
  }
  for (const status of ['match','mismatch','unsupported','unchecked','unavailable']) keys.add('Web.Checksum.'+status)
  for(const key of ['ScreenshotBtn','PopUpScreenBtn','RecordStartBtn','RecordStopBtn','RecordStatus'])keys.add(key)
  const game=readFileSync(new URL('../../app/src/main/java/com/tele/u8emulator/Game.java',import.meta.url),'utf8')
  for(const [,key] of game.matchAll(/RuntimeText\.get\(\w+,"([^"]+)"\)/g)) keys.add(key)
  assert.ok(keys.size > 30)
  for (const file of readdirSync(dir).filter(name=>name.endsWith('.lc'))) {
    const messages = parseLocale(readFileSync(new URL(file,dir),'utf8'))
    for (const key of keys) assert.ok(messages[key],file+' missing '+key)
  }
})

test('locale parser preserves embedded equals and native escapes',()=>{
  assert.equal(parseLocale(' # comment=a\r\n A.B = foo=bar\\nnext ')['A.B'],'foo=bar\nnext')
})

test('stored choice, browser region matching and English fallback',()=>{
  const ids = ['de_DE','zh_CN','en_US']
  assert.equal(matchLocale(ids,['de_DE','zh-CN']),'de_DE')
  assert.equal(matchLocale(ids,['xx','zh-Hans']),'zh_CN')
  assert.equal(matchLocale(ids,['pt-BR']),'en_US')
})
