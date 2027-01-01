// A repeatable, offline allocation workload. No network, handset files or user data.
(function () {
  'use strict';
  const emit = typeof print === 'function' ? print : console.log;
  const source = JSON.stringify(Array.from({length: 1024}, (_, id) => ({
    id, title: 'Station ' + (id * 139 % 1024),
    value: (id * 719) % 983, active: (id & 7) !== 0,
    samples: [id, id + 1, id + 2, id + 3, id + 4]
  })));
  let checksum = 0;
  const recent = [];
  // Retain four generations while producing 96, as a short list might during updates.
  for (let pass = 0; pass < 96; pass++) {
    const data = JSON.parse(source);
    const index = new Map();
    for (const row of data) {
      if (row.active) index.set(row.id, row);
    }
    const rows = Array.from(index.values()).sort((a, b) => a.value - b.value || a.id - b.id);
    recent[pass % 4] = rows;
    const visible = rows.slice(pass, pass + 8)
      .map(row => row.title + ' ' + row.samples.join('/')).join('\n');
    checksum = (Math.imul(checksum, 31) + visible.length + rows[pass].id) >>> 0;
  }
  const answer = checksum + recent.reduce((s, rows, i) => s + rows[i].value, 0);
  emit('OPENFLIP_LIST_RESULT ' + answer);
})();
