import type { Entry, OnlineModel } from '../../sdk'

export type LauncherTab = 'all'|'recent'|'online'|'plugins'|'settings'
export type ModelFilters = {family:string,kind:string,search:string}
export const emptyFilters=():ModelFilters=>({family:'',kind:'',search:''})
export const families: Record<number,string> = {3:'ES PLUS',4:'ClassWiz',5:'ClassWiz II',6:'5800P',7:'MathPrint',8:'Solar II',9:'EPS6800',10:'EPS6009',11:'EPS9500',12:'EPS6800',13:'MultiView'}

function matches(filters:ModelFilters, family:string, real:boolean, fields:(string|null|undefined)[]) {
  return (!filters.family || family===filters.family) &&
    (!filters.kind || (real ? 'real' : 'emu')===filters.kind) &&
    fields.join(' ').toLowerCase().includes(filters.search.trim().toLowerCase())
}
const runningFirst=(a:Entry['state'],b:Entry['state'])=>Number(b==='running')-Number(a==='running')

export function filterLocalModels(models:Entry[], filters:ModelFilters, tab:LauncherTab,
    recent:string[], ready:Set<string>, selected:string) {
  const recentRank=(id:string)=>{
    const rank=recent.indexOf(id)
    return rank<0?recent.length:rank
  }
  const order=(m:Entry)=>ready.has(m.id)?0:m.id===selected?1:m.name.startsWith('fx-')?2:3
  return models.filter(m=>(tab==='all'||recent.includes(m.id)) &&
    matches(filters,String(m.hardware),m.real,[m.name,m.folder,families[m.hardware],m.version,...(m.romNames??[])]))
    .sort((a,b)=>{
      const byState=runningFirst(a.state,b.state)
      if(byState) return byState
      if(tab==='recent') return recentRank(a.id)-recentRank(b.id)
      return order(a)-order(b) || (order(a)===0?recentRank(a.id)-recentRank(b.id):0)
        || a.name.localeCompare(b.name,'en',{numeric:true})
    })
}

export function filterOnlineModels(models:OnlineModel[], filters:ModelFilters, ready:Set<string>) {
  const order=[...ready].reverse()
  const rank=(m:OnlineModel)=>m.instanceId && order.includes(m.instanceId)?order.indexOf(m.instanceId):order.length
  return models.filter(m=>matches(filters,m.family,m.real,[m.id,m.name,m.family]))
    .sort((a,b)=>runningFirst(a.state,b.state) || rank(a)-rank(b))
}
