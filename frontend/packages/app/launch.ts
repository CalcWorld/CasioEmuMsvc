// A launch is counted only after the target page receives a worker frame.
export type LaunchTarget = {id:string, token:string, online:boolean}
export type LaunchResult = LaunchTarget & {ready:boolean}
export const launchReadyTimeout=20_000
const fallbackKey='casioemu.same-page-launch'
const resultKey='casioemu.same-page-launch-result'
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
export function reportLaunch(id:string,token:string,ready:boolean) {
  if (!token) return
  // When a launcher deliberately navigated this page, its per-tab marker
  // takes priority over any unrelated opener (e.g. another application tab).
  try {
    const target:LaunchTarget|null=JSON.parse(sessionStorage.getItem(fallbackKey)??'null')
    if(target?.id===id&&target.token===token){
      sessionStorage.removeItem(fallbackKey)
      if(ready&&!target.online) rememberRecent(id)
      sessionStorage.setItem(resultKey,JSON.stringify({...target,ready}))
      return
    }
  } catch { /* Use an opener when available. */ }
  window.opener?.postMessage({type:'casio-launch-result',id,token,ready},location.origin)
}
