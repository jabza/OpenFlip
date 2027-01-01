// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Joeri Van Dooren ON6URE / Guru-RF
// From OpenX6X00 src/screen_saver.c, via OX62 src/display/rain.{cpp,hpp}
// at 3b4d007a1bf6581cf9e73df77cc028ddcd6c09ac. OX62 applies GPL v3
// under LGPL 2.1 section 3. OpenFlip adapts FullRain to JavaScript,
// a configurable grid and a pre-coloured Canvas 2D glyph atlas.
class FullRain {
  static frameMs = 66;
  static fade = 4;
  static sheet;

  constructor(columns, rows) {
    this.rows = rows;
    this.columns = Array.from({length: columns}, () => ({sign: new Uint8Array(rows)}));
    this.seed = 0x2545f491;
  }

  random(n) {
    let s = this.seed || 0x1d872b41;
    s ^= s << 13;
    s ^= s >>> 17;
    s ^= s << 5;
    this.seed = s >>> 0;
    return this.seed % n;
  }

  reset(c, now, first) {
    c.head = -this.random(first ? this.rows * 2 : Math.floor(this.rows / 2));
    c.len = FullRain.fade + 3 + this.random(10);
    c.period = 45 + this.random(100);
    c.due = (now + this.random(c.period)) >>> 0;
    c.waits = !first;
    for (let row = 0; row < this.rows; row++) c.sign[row] = this.random(OPENFLIP_RAIN.length);
  }

  start(now) {
    this.moved = now;
    this.began = now;
    this.seed ^= now;
    for (const c of this.columns) this.reset(c, now, true);
    this.step(now);
    this.begins = true;
  }

  move(now) {
    if (this.begins) {
      this.begins = false;
      return true;
    }
    if (((now - this.moved) >>> 0) < FullRain.frameMs) return false;
    this.moved = now;
    return this.step(now);
  }

  step(now) {
    let seen = false;
    for (const c of this.columns) {
      const from = c.head;
      // Compare 32-bit millisecond clocks across wraparound. A delayed
      // frame may catch up by two rows, never by the whole pause.
      for (let i = 0; i < 2 && ((now - c.due) | 0) >= 0; i++) {
        c.due = (c.due + c.period) >>> 0;
        c.head++;
        if (c.head >= 0 && c.head < this.rows) c.sign[c.head] = this.random(OPENFLIP_RAIN.length);
        const turn = this.random(2) ? c.head - 1 : c.head - c.len + this.random(FullRain.fade);
        if (turn >= 0 && turn < this.rows && !this.random(3))
          c.sign[turn] = this.random(OPENFLIP_RAIN.length);
      }
      if (((now - c.due) | 0) >= 0) c.due = (now + c.period) >>> 0;
      if (c.head === from) continue;
      c.waits = false;
      if (c.head >= 0 && from - c.len < this.rows) seen = true;
      if (c.head - c.len >= this.rows) this.reset(c, now, false);
    }
    return seen;
  }

  static makeSheet() {
    const canvas = document.createElement('canvas');
    canvas.width = OPENFLIP_RAIN.length * 16;
    canvas.height = (FullRain.fade + 2) * 24;
    const context = canvas.getContext('2d');
    const image = context.createImageData(canvas.width, canvas.height);
    // Row zero holds the heads. Subsequent rows hold a full-strength
    // trail and four fades. Match OX62's on_black integer rounding.
    for (let kind = 0; kind < FullRain.fade + 2; kind++) {
      const colour = kind === 0 ? 0xc8ffc8 : 0x00ff40;
      const strength = 255 - Math.floor(Math.max(0, kind - 1) * 215 / FullRain.fade);
      OPENFLIP_RAIN.forEach((glyph, sign) => {
        for (let i = 0; i < 16 * 24; i++) {
          const cover = parseInt(glyph[i], 16) * 17;
          const alpha = strength === 255 ? cover : cover === 255 ? strength : (cover * strength) >> 8;
          if (alpha <= 2) continue;
          const x = sign * 16 + i % 16, y = kind * 24 + Math.floor(i / 16);
          const offset = 4 * (y * canvas.width + x);
          image.data[offset] = Math.floor((colour >> 16) * alpha / 255);
          image.data[offset + 1] = Math.floor(((colour >> 8) & 255) * alpha / 255);
          image.data[offset + 2] = Math.floor((colour & 255) * alpha / 255);
          image.data[offset + 3] = 255;
        }
      });
    }
    context.putImageData(image, 0, 0);
    return canvas;
  }

  draw(ctx, yOffset = 0) {
    FullRain.sheet ??= FullRain.makeSheet();
    ctx.clearRect(0, 0, ctx.canvas.width, ctx.canvas.height);
    for (let col = 0; col < this.columns.length; col++) {
      const c = this.columns[col];
      if (c.waits) continue;
      for (let row = Math.max(0, c.head - c.len); row <= Math.min(this.rows - 1, c.head); row++) {
        const behind = c.head - row;
        const kind = behind ? 1 + Math.max(0, behind - (c.len - FullRain.fade)) : 0;
        ctx.drawImage(FullRain.sheet, 16 * c.sign[row], 24 * kind, 16, 24,
          16 * col, yOffset + 24 * row, 16, 24);
      }
    }
  }
}

// OpenFlip uses the OX62 frame clock with short, independently staggered
// streams. The compact signs themselves travel one whole row per step.
class PhoneRain extends FullRain {
  falling = false;
  reset(c, now) {
    c.len = 16 + this.random(3);
    c.span = c.len + 2 + this.random(3);
    c.head = this.random(c.span);
    c.period = 103 + this.random(52);
    c.due = (now + this.random(c.period)) >>> 0;
    for (let row = 0; row < this.rows; row++) c.sign[row] = this.random(OPENFLIP_MATRIX.marks.length);
  }

  step(now) {
    let changed = false;
    for (const c of this.columns) {
      if (((now - c.due) | 0) < 0) continue;
      c.head = (c.head + 1) % c.span;
      const count = OPENFLIP_MATRIX.marks.length, next = this.random(count);
      if (this.falling) {
        c.sign.copyWithin(1, 0);
        c.sign[0] = next;
      } else {
        for (let row = c.head; row < this.rows; row += c.span) c.sign[row] = next;
      }
      if (!this.random(6)) {
        const row = (c.head + c.span - 2 - this.random(c.len-3)) % c.span;
        c.sign[row] = (c.sign[row] + 1 + this.random(count-1)) % count;
      }
      c.due = (c.due + c.period) >>> 0;
      if (((now - c.due) | 0) >= 0) c.due = (now + c.period) >>> 0;
      changed = true;
    }
    return changed;
  }

  // Clock strokes are made of the same signs as the moving columns. Only
  // their intensity changes. Only the cover keeps space for the date.
  drawHome(ctx, time, cover = false) {
    const {marks, digits, ink} = OPENFLIP_MATRIX;
    if (!this.tile) {
      this.tile = document.createElement('canvas');
      this.tile.width = marks.length * 8;
      this.tile.height = ink.length * 10;
      const pen = this.tile.getContext('2d');
      ink.forEach((colour, kind) => {
        pen.fillStyle = '#' + colour;
        marks.forEach((mark, i) => mark.forEach((bits, y) => {
          for (let x = 0; x < 5; x++) if (bits & (16 >> x))
            pen.fillRect(i*8+1+x, 10*kind+1+y, 1, 1);
        }));
      });
    }
    ctx.clearRect(0, 0, 240, 320);
    for (let col = 0; col < 30; col++) {
      const c = this.columns[col];
      const rows = cover ? 20 : 26;
      const green = c.len - 4 - col%5;
      for (let row = 0; row < rows; row++) {
        if (cover && row >= rows - 3 && col >= 8 && col < 22) continue;
        const y = row - (cover ? 6 : 9), inset = time && y >= 0 && y < 7;
        let lit = inset && (col === 14 || col === 15) && (y === 2 || y === 4);
        if (inset) {
          for (const [x, index] of [[2,0],[8,1],[17,3],[23,4]]) {
            if (col >= x && col < x + 5)
              lit = digits[Number(time[index])][y] & (16 >> (col - x));
          }
        }
        const behind = (c.head + 2*c.span - row) % c.span;
        if (behind >= c.len) continue;
        let kind = behind ? 1 + Math.min(4, Math.floor(5*(behind-1)/green)) : 0;
        if (lit) kind = 6 + Math.floor(behind*(ink.length-7)/(c.len-1));
        ctx.drawImage(this.tile, c.sign[row]*8, kind*10, 8, 10,
          col*8, (cover ? 30 : 28) + row*10, 8, 10);
      }
    }
  }
}
