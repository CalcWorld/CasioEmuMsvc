import assert from 'node:assert/strict'
import { test } from 'node:test'
import { shortcuts, InputState } from '../packages/sdk/input.ts'

test('overlapping physical keys, repeats, mixed pointer and keyboard release order', () => {
  const events = []
  const input = new InputState((code, down) => events.push([code,down]))
  input.down('KeyQ',7)
  input.down('KeyQ',7)
  input.down('Digit1',0)
  input.down('p1',0)
  input.down('p2',16)
  input.up('Digit1')
  input.up('KeyQ')
  input.up('p2')
  input.up('p1')
  assert.deepEqual(events,[[7,true],[0,true],[16,true],[7,false],[16,false],[0,false]])
})

test('dragging out transfers ownership, blur releases physical keys, unlock sends one up', () => {
  const events = []
  const input = new InputState((...ev) => events.push(ev))
  input.down('p1',5)
  input.toggle(5)
  input.up('p1')
  input.down('KeyQ',7)
  input.release(true)
  assert.equal(input.locked(5),true)
  input.toggle(5)
  input.release()
  assert.deepEqual(events,[[5,true],[7,true],[7,false],[5,false]])
})

test('SDL shortcuts use model bindings and preserve keypad overrides', () => {
  const lookup = shortcuts([[0,'q'],[1,'Keypad *'],[2,'Return'],[3,'Up'],[4,'Space'],
    [5,'Backspace'],[6,'PageDown'],[7,'F4'],[8,'Keypad 1'],[9,'1'],[10,'Q']])
  for (const [key,physical,code] of [['Q','KeyQ',0],['*','Digit8',1],['Enter','NumpadEnter',2],
    ['ArrowUp','ArrowUp',3],[' ','Space',4],['Delete','Delete',5],['PageDown','PageDown',6],
    ['F4','F4',7],['1','Numpad1',8],['1','Digit1',9],['z','KeyZ',undefined]])
    assert.equal(lookup(key,physical),code)
})
