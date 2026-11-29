function fail(m) { throw new Error(m || 'Assertion failed') }
function assert(v, m) { if (!v) fail(m) }
assert.ok = assert
assert.equal = (a, b, m) => { if (a != b) fail(m || `${a} == ${b}`) } // eslint-disable-line eqeqeq
assert.strictEqual = (a, b, m) => { if (a !== b) fail(m || `${a} === ${b}`) }
assert.notEqual = (a, b, m) => { if (a == b) fail(m) } // eslint-disable-line eqeqeq
assert.deepEqual = assert.deepStrictEqual = (a, b, m) => { if (JSON.stringify(a) !== JSON.stringify(b)) fail(m) }
assert.fail = fail
export default assert
export const { ok, equal, strictEqual, notEqual, deepEqual, deepStrictEqual } = assert
