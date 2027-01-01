// Run unchanged with node, jsc, or the sibling HTML page. Functional checks only.
(function () {
  'use strict';
  const page = typeof document !== 'undefined';
  const failures = [];
  function report(line) {
    if (page) {
      const row = document.createElement('li');
      row.textContent = line;
      if (line.startsWith('FAIL')) row.className = 'failed';
      document.getElementById('results').appendChild(row);
    } else if (typeof print === 'function') print(line);
    else console.log(line);
  }
  function equal(actual, expected) {
    if (actual !== expected) throw new Error(String(actual) + ' != ' + String(expected));
  }
  function check(label, fn) {
    try {
      fn();
      report('PASS  ' + label);
    } catch (err) {
      failures.push(label);
      report('FAIL  ' + label + ' / ' + String(err));
    }
  }

  function update(state, i) {
    if ((i & 3) === 1) {
      state.value += 3;
      state.rises++;
    } else {
      state.value--;
    }
    state.sum += state.value;
  }
  check('JS properties', function () {
    const state = { value: 7, rises: 0, sum: 0 };
    for (let i = 0; i < 400000; i++) update(state, i);
    // Each group of four visits 6, 9, 8, 7 and returns to the initial value.
    equal(state.value, 7);
    equal(state.rises, 100000);
    equal(state.sum, 3000000);
  });

  // OX62 0032–0034. Exercise hot loops on both sides of the empty-storage case.
  function iterated(map, set) {
    let value = 0;
    for (const [k, v] of map) value = value * 10 + k + v;
    for (const n of set) value = value * 10 + n;
    return value;
  }
  function visited(map) {
    let sum = 0;
    map.forEach((v, k) => { sum = sum * 10 + k + v; });
    return sum;
  }
  check('Map and Set iteration', function () {
    const map = new Map(), set = new Set();
    for (let i = 0; i < 20000; i++) {
      equal(iterated(map, set), 0);
      equal(visited(map), 0);
    }
    map.set(1, 2).set(3, 4);
    set.add(5).add(6);
    for (let i = 0; i < 20000; i++) {
      equal(iterated(map, set), 3756);
      equal(visited(map), 37);
    }
    map.clear();
    set.clear();
    equal(iterated(map, set), 0);
    equal(visited(map), 0);
  });
  function truncate(a) {
    a.length = 1;
    a.length = 3;
    return a.length === 3 && !(1 in a) && !(2 in a);
  }
  check('Array truncation', function () {
    for (let i = 0; i < 20000; i++) {
      equal(truncate([1, 2, 3]), true);
      equal(truncate([1.5, 2.5, 3.5]), true);
      equal(truncate([null, {}, 'text']), true);
    }
  });

  // OX62 0035–0036. Exercise the host clock before Intl builds its zone list.
  check('RegExp legacy and Unicode folding', function () {
    for (const [letter, ascii] of [['\u212a', 'k'], ['\u017f', 'S']]) {
      const legacy = new RegExp(letter, 'i');
      equal(legacy.test(letter), true);
      equal(legacy.test(ascii), false);
      equal(new RegExp(letter, 'iu').test(ascii), true);
      equal(new RegExp('(?<=' + letter + ')x', 'i').test(ascii + 'x'), false);
    }
  });
  check('Local date before and after Intl', function () {
    const dates = [0, 6].map(month => new Date(Date.UTC(2024, month, 15, 12)));
    const before = dates.map(d => d.getTimezoneOffset());
    const local = new Intl.DateTimeFormat('en', {hour: '2-digit', minute: '2-digit', hourCycle: 'h23'});
    const utc = new Intl.DateTimeFormat('en', {timeZone: 'UTC', hour: '2-digit', minute: '2-digit', hourCycle: 'h23'});
    dates.forEach((d, i) => {
      equal(new Date(+d).getTimezoneOffset(), before[i]);
      equal(local.format(d), utc.format(+d - before[i] * 60000));
    });
  });

  // OX62 0038–0039. Keep the property key dynamic and mix int32/double lastIndex.
  function resize(a, name, size) {
    a[name] = size;
    return a[name];
  }
  check('Computed length and mixed numeric indices', function () {
    const re = /b/g;
    for (let i = 0; i < 20000; i++) {
      const a = i & 1 ? [1, 2, 3] : [1.5, 2.5, 3.5];
      equal(resize(a, 'length', 1), 1);
      equal(resize(a, 'length', i & 2 ? '3' : 3), 3);
      equal(2 in a, false);
      re.lastIndex = i & 1 ? 1 : 2.5;
      equal(re.test('ab'), !!(i & 1));
      equal(re.lastIndex, i & 1 ? 2 : 0);
    }
    equal(resize([], 'other', 7), 7);
  });

  // A tiny local module with no imports. All lengths fit in one LEB128 byte.
  // The four functions are add32, add64, put(address, value), get(address).
  function section(id, bytes) { return [id, bytes.length, ...bytes]; }
  function body(bytes) { return [bytes.length + 2, 0, ...bytes, 0x0b]; }
  function expose(name, kind, index) {
    return [name.length, ...Array.from(name, c => c.charCodeAt(0)), kind, index];
  }
  function instantiate() {
    if (typeof WebAssembly === 'undefined') throw new Error('WebAssembly unavailable');
    const i32 = 0x7f, i64 = 0x7e;
    const bytes = new Uint8Array([
      0, 97, 115, 109, 1, 0, 0, 0,
      ...section(1, [4,
        0x60, 2, i32, i32, 1, i32,
        0x60, 2, i64, i64, 1, i64,
        0x60, 2, i32, i32, 0,
        0x60, 1, i32, 1, i32]),
      ...section(3, [4, 0, 1, 2, 3]),
      ...section(5, [1, 1, 1, 1]), // One page, minimum and maximum.
      ...section(7, [5, ...expose('add32', 0, 0), ...expose('add64', 0, 1),
        ...expose('put', 0, 2), ...expose('get', 0, 3), ...expose('memory', 2, 0)]),
      ...section(10, [4,
        ...body([0x20, 0, 0x20, 1, 0x6a]),
        ...body([0x20, 0, 0x20, 1, 0x7c]),
        ...body([0x20, 0, 0x20, 1, 0x36, 2, 0]),
        ...body([0x20, 0, 0x28, 2, 0])])
    ]);
    return new WebAssembly.Instance(new WebAssembly.Module(bytes)).exports;
  }
  let wasm;
  check('Wasm module', function () { wasm = instantiate(); });
  if (wasm) {
    check('Wasm i32', function () {
      equal(wasm.add32(2700, 20), 2720);
      equal(wasm.add32(0x7fffffff, 1), -2147483648);
    });
    check('Wasm i64', function () {
      // Above Number.MAX_SAFE_INTEGER to reveal accidental conversion to Number.
      equal(wasm.add64(BigInt('9007199254740993'), BigInt(8)), BigInt('9007199254741001'));
      equal(wasm.add64(BigInt('9223372036854775807'), BigInt(1)), BigInt('-9223372036854775808'));
    });
    check('Wasm memory', function () {
      const view = new DataView(wasm.memory.buffer);
      equal(view.byteLength, 65536);
      wasm.put(1, 0x12345678);
      equal(view.getUint32(1, true), 0x12345678);
      view.setInt32(view.byteLength - 4, -2720, true);
      equal(wasm.get(view.byteLength - 4), -2720);
    });

    // OX62 0040–0043. Keep distinct i64s below the operation, then consume
    // them and the original count so register clobbers affect the answer.
    function pressured(op, depth) {
      const live = [];
      for (let i = 0; i < depth; i++) live.push(0x20, 2, 0x42, i, 0x7c); // guard + i
      // An extra i32 forces an odd register count. Save the result in local
      // 2, extend the surviving i32, then add it back before folding guards.
      const odd = depth === 1;
      if (odd) live.push(0x20, 2, 0xa7);
      const recover = odd ? [0x21, 2, 0xad, 0x20, 2, 0x7c] : [];
      const bytes = new Uint8Array([
        0, 97, 115, 109, 1, 0, 0, 0,
        ...section(1, [1, 0x60, 3, 0x7e, 0x7e, 0x7e, 1, 0x7e]),
        ...section(3, [1, 0]), ...section(7, [1, ...expose('run', 0, 0)]),
        ...section(10, [1, ...body([...live, 0x20, 0, ...op,
          0x20, 1, 0x85, ...recover, ...Array(depth).fill(0x7c)])])
      ]);
      return new WebAssembly.Instance(new WebAssembly.Module(bytes)).exports.run;
    }
    const u64 = a => BigInt.asUintN(64, a);
    const rot = (a, n) => (u64(a) << n) | (u64(a) >> (64n - n));
    // i64.const 0, comparison, if (result i64) 17 else -1 end.
    const branch = cmp => [0x42, 0, cmp, 0x04, 0x7e, 0x42, 17, 0x05, 0x42, 0x7f, 0x0b];
    for (const [name, op, expected] of [
      ['mul', [0x20, 1, 0x7e], (a, b) => a * b],
      ['lt_u zero', branch(0x54), () => -1n],
      ['ge_u zero', branch(0x5a), () => 17n],
      ['div_s constant', [0x42, 37, 0x7f], a => a / 37n],
      ['rem_u constant', [0x42, 37, 0x82], a => u64(a) % 37n],
      ['xor constant', [0x42, 37, 0x85], a => a ^ 37n],
      ['shl', [0x20, 1, 0x86], (a, b) => a << (b & 63n)],
      ['shr_s', [0x20, 1, 0x87], (a, b) => a >> (b & 63n)],
      ['shr_u', [0x20, 1, 0x88], (a, b) => u64(a) >> (b & 63n)],
      ['rotl', [0x20, 1, 0x89], (a, b) => rot(a, b & 63n)],
      ['rotr', [0x20, 1, 0x8a], (a, b) => rot(a, -b & 63n)]
    ]) check('Wasm i64 ' + name, function () {
      const guard = 0x3210fedc89abcdefn;
      const counts = [0n, 1n, 31n, 32n, 33n, 63n, 64n, -0x123456789abcdeffn];
      for (const depth of [1, 3]) {
        const run = pressured(op, depth);
        const sum = depth === 1 ? guard + (guard & 0xffffffffn) : 3n * guard + 3n;
        for (const a of [0n, 0x12345678fedcba98n, -0x7654321001234567n]) {
          for (const b of counts) {
            const want = BigInt.asIntN(64, (expected(a, b) ^ b) + sum);
            for (let i = 0; i < 100; i++) equal(run(a, b, guard), want);
          }
        }
      }
    });
  }
  const result = failures.length ? 'OPENFLIP_WEB_ENGINE_FAIL' : 'OPENFLIP_WEB_ENGINE_OK';
  if (page) {
    document.documentElement.dataset.engine = result;
    document.getElementById('status').textContent = failures.length ? 'Failed' : 'Passed';
    if (typeof console !== 'undefined') console.log(result);
  } else {
    report(result);
    if (failures.length) throw new Error('Failed ' + failures.join(', '));
  }
})();
