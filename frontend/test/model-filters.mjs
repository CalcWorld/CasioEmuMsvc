import assert from 'node:assert/strict'
import { test } from 'node:test'
import { emptyFilters, localFamilies, filterLocalModels, filterOnlineModels } from '../packages/app/launcher/modelFilters.ts'

const local=(id,name,state='off',extra={})=>({id,name,state,folder:id,hardware:5,family:'CWII',familyOrder:23,real:true,...extra})
const online=(id,name,state='off',extra={})=>({id,name,state,family:'CW II',real:true,
  instanceId:state==='off'?null:id+'-active',...extra})
const ids=models=>models.map(m=>m.id)

test('local filters cover name, folder, family, firmware and version',()=>{
  const rows=[local('fixture-a','First', 'off',{version:'Release Q1',romNames:['fx-115ES PLUS','fx-991ES PLUS C']}),
    local('fixture-b','Second','off',{hardware:3,family:'ESP',familyOrder:13,real:false,version:'Release Q2'})]
  const filtered=(filters)=>ids(filterLocalModels(rows,filters,'all',[],new Set(),''))
  assert.deepEqual(filtered({family:'CWII',kind:'real',search:'  cwII  '}),['fixture-a'])
  assert.deepEqual(filtered({family:'ESP',kind:'emu',search:'Q2'}),['fixture-b'])
  assert.deepEqual(filtered({...emptyFilters(),search:'fixture-A'}),['fixture-a'])
  assert.deepEqual(filtered({...emptyFilters(),search:'991es plus c'}),['fixture-a'])
  assert.deepEqual(filtered({family:'CWII',kind:'emu',search:''}),[])
})

test('local series follow core order, including ROM variants and W192',()=>{
  const rows=['EPS6800_W192','ESP2nd','ESP','ES','EPS6800','ESP'].map((family,i)=>
    local(String(i),'Demo','off',{family,hardware:[12,3,3,3,9,3][i],familyOrder:[51,14,13,12,39,13][i]}))
  assert.deepEqual(localFamilies(rows),['ES','ESP','ESP2nd','EPS6800','EPS6800_W192'])
  const filtered=selection=>ids(filterLocalModels(rows,{...emptyFilters(),...selection},'all',[],new Set(),''))
  assert.deepEqual(filtered({search:'w192'}),['0'])
  assert.deepEqual(filtered({family:'ESP'}),['2','5'])
})

test('local order preserves running-first, confirmed recency, selection and natural sorting',()=>{
  const rows=[local('b','Beta','running'),local('a','Alpha','running'),local('10','fx-10'),
    local('2','fx-2'),local('selected','Selected'),local('last','Other')]
  const recent=['b','a','10']
  const ready=new Set(['a','b'])
  assert.deepEqual(ids(filterLocalModels(rows,emptyFilters(),'all',recent,ready,'selected')),['b','a','selected','2','10','last'])
  assert.deepEqual(ids(filterLocalModels(rows,emptyFilters(),'recent',recent,ready,'selected')),['b','a','10'])
  assert.deepEqual(ids(filterLocalModels(rows,emptyFilters(),'all',[],new Set(),'selected')),['a','b','selected','2','10','last'])
  assert.deepEqual(ids(rows),['b','a','10','2','selected','last'])
})

test('online keeps provider order within tiers and ranks only confirmed active instance IDs',()=>{
  const rows=[online('off','Available'),online('b','Second','running'),online('waiting','Pending','starting'),
    online('a','First','running'),online('es','ES EMU','off',{family:'ES',real:false})]
  const filters=emptyFilters()
  assert.deepEqual(ids(filterOnlineModels(rows,filters,new Set(['a']))),['b','a','off','waiting','es'])
  assert.deepEqual(ids(filterOnlineModels(rows,filters,new Set(['b-active','a-active']))),['a','b','off','waiting','es'])
  assert.deepEqual(ids(filterOnlineModels(rows,{family:'ES',kind:'emu',search:'  emu  '},new Set())),['es'])
})
