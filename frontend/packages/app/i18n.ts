import type { PluginTranslations } from '../sdk'
import { watchEffect } from 'vue'
import { preference } from './preferences'
import { matchLocale, parseLocale } from './locale'

const files = import.meta.glob('../../../CasioEmuMsvc/locales/*.lc', {
  eager:true, query:'?raw', import:'default'
}) as Record<string,string>
const messages = Object.fromEntries(Object.entries(files).map(([path,raw]) =>
  [path.split('/').pop()!.slice(0,-3),parseLocale(raw)]))
export const languages = Object.entries(messages).map(([id,dict])=>({
  id, name:dict['Localization.LanguageName'] || id
}))
export const locale=preference('locale',raw=>matchLocale(Object.keys(messages),[raw || '',...navigator.languages]))
export function t(key:string) {
  return messages[locale.value][key] ?? messages.en_US[key] ?? key
}
export function pluginText({locales}:PluginTranslations,key:string,fallback=key) {
  for(const id of [locale.value,'en_US']){
    const value=locales?.[id]?.[key]
    if(typeof value==='string')return value
  }
  return fallback===key?t(key):fallback
}
watchEffect(()=>{ document.documentElement.lang = locale.value.replace('_','-') })
export function format(key:string,...args:(string|number)[]){
  let i=0
  return t(key).replace(/%(?:ll|z)?[sudi]/g,()=>String(args[i++]))
}
