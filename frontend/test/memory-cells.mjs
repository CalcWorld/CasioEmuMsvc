import {test} from 'node:test'
import assert from 'node:assert/strict'
import {parseHexCells} from '../packages/app/memory-cells.ts'

test('parse complete hex cells at the selected space width and boundary',()=>{
  assert.deepEqual(parseHexCells('A1 B2\nC3 D',2,10),[0xa1,0xb2,0xc3])
  assert.deepEqual(parseHexCells('a b C f',1,3),[10,11,12])
  assert.deepEqual(parseHexCells('1234 abCD e',4,2),[0x1234,0xabcd])
  assert.deepEqual(parseHexCells('A1B2C3',2,2),[0xa1,0xb2])
  assert.deepEqual(parseHexCells('F',2,1),[])
  assert.deepEqual(parseHexCells('00',2,0),[])
  assert.equal(parseHexCells('A1 invalid B2',2,10),undefined)
  assert.equal(parseHexCells('0xA1',2,10),undefined)
})
