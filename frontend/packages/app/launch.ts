import type { Presentation } from '../sdk'
import { reportHostLaunch } from './host'
// A launch is counted only after the target page receives a worker frame.
export type LaunchTarget = {id:string, token:string, online:boolean}
export type LaunchResult = LaunchTarget & {ready:boolean,limited?:boolean}
export const launchReadyTimeout=20_000
const fallbackKey='casioemu.same-page-launch'
const resultKey='casioemu.same-page-launch-result'
// A new popup inherits its opener's sessionStorage. Reloads and direct links
// have no matching attempt and read the layout from the service instead.
const previewKey='casioemu.panel-preview'
type Preview=LaunchTarget & {presentation:Presentation,modelId?:string}
export function stagePreview(target:LaunchTarget,p:Partial<Presentation> & {modelId?:string}) {
  if(!p.panelRevision || !p.face || !p.source) return
  const {panelRevision,face,source,board,panelSvg,name,width,height}=p
  try {
    sessionStorage.setItem(previewKey,JSON.stringify({...target,modelId:p.modelId,presentation:{panelRevision,face,source,board,panelSvg,name,width,height}}))
  } catch { /* Storage may be disabled. */ }
}
export function takePreview(id:string,token:string):Preview|undefined {
  if(!token) return
  try {
    const data=JSON.parse(sessionStorage.getItem(previewKey)??'null')
    if(data?.id===id && data.token===token) {
      sessionStorage.removeItem(previewKey)
      return data
    }
  } catch { /* Fall back to live metadata. */ }
}
const recentKey='recentModels'
export function launchToken() {
  return Array.from(crypto.getRandomValues(new Uint32Array(4)),n=>n.toString(16).padStart(8,'0')).join('')
}
export function readRecent():string[] {
  try {
    const value:unknown=JSON.parse(localStorage.getItem(recentKey)??'[]')
    return Array.isArray(value)?value.filter((id):id is string=>typeof id==='string'):[]
  } catch { return [] }
}
export function forgetRecent(id:string) {
  const recent=readRecent().filter(old=>old!==id)
  try { localStorage.setItem(recentKey,JSON.stringify(recent)) } catch { /* Storage can be unavailable. */ }
  return recent
}
export function rememberRecent(id:string) {
  const recent=[id,...readRecent().filter(old=>old!==id)].slice(0,12)
  try { localStorage.setItem(recentKey,JSON.stringify(recent)) } catch { /* Storage can be unavailable. */ }
  return recent
}
export function setSamePageLaunch(target:LaunchTarget) {
  try { sessionStorage.setItem(fallbackKey,JSON.stringify(target)) } catch { /* Still open the emulator. */ }
}
export function consumeSamePageResult():LaunchResult|undefined {
  try {
    const value=sessionStorage.getItem(resultKey)
    sessionStorage.removeItem(resultKey)
    sessionStorage.removeItem(fallbackKey)
    if(value) return JSON.parse(value)
  } catch { /* Ignore inaccessible or invalid storage. */ }
}
export function reportLaunch(id:string,token:string,ready:boolean,limited=false) {
  if (!token) return
  // When a launcher deliberately navigated this page, its per-tab marker
  // takes priority over any unrelated opener (e.g. another application tab).
  try {
    const target:LaunchTarget|null=JSON.parse(sessionStorage.getItem(fallbackKey)??'null')
    if(target?.id===id&&target.token===token){
      sessionStorage.removeItem(fallbackKey)
      if(ready&&!target.online) rememberRecent(id)
      sessionStorage.setItem(resultKey,JSON.stringify({...target,ready,limited}))
      return
    }
  } catch { /* Use an opener when available. */ }
  const result={type:'casio-launch-result',id,token,ready,limited}
  if(!reportHostLaunch(result))window.opener?.postMessage(result,location.origin)
}
