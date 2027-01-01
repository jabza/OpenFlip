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
// streams. Brightness advances by one row. The signs move only in fall mode.
class PhoneRain extends FullRain {
  static heads = 4;
  static clockInk = PhoneRain.heads + 5;
  static minTrail = 16;
  static maxTrail = 23;
  static dripPath = [0,0,1,1,2,2,3,4,5,6,7,8,9,10,11,12];
  falling = false;

  // Each new head carries its own tail length. Old letters already on
  // screen continue to fade undisturbed when another stream starts.
  startTrail(c) {
    c.len = PhoneRain.minTrail + this.random(PhoneRain.maxTrail - PhoneRain.minTrail + 1);
    c.span = c.len + 1 + (this.random(5) === 0 ? 1 : 0);
    const limit = this.random(4) ? PhoneRain.minTrail : c.len;
    c.green = 4 + this.random(limit-3);
    c.peak = this.random(PhoneRain.heads);
    c.age = 0;
  }

  feed(c, row) {
    if (c.age >= c.span) this.startTrail(c);
    const age = c.age++;
    c.greenInk[row] = age ? Math.min(PhoneRain.clockInk-1,
      PhoneRain.heads + Math.floor(4*(age-1)/(c.green-1))) : c.peak;
    // Drop out of the head colours on the next step, then use the
    // remaining shades to reach dark green just before the gap.
    if (age >= c.len) { c.glow[row] = 0; return; }
    let ink = PhoneRain.clockInk + c.peak;
    if (age) {
      ink += PhoneRain.heads;
      ink += Math.floor((age-1)*(OPENFLIP_MATRIX.ink.length-1-ink)/(c.len-2));
    }
    c.glow[row] = ink;
  }

  reset(c, now) {
    if (c === this.columns[0]) this.drip = {col:-1, born:now};
    c.greenInk = new Uint8Array(this.rows);
    c.glow = new Uint8Array(this.rows);
    c.period = 74 + this.random(53);
    c.due = (now + this.random(c.period)) >>> 0;
    this.startTrail(c);
    c.age = this.random(c.span);
    for (let row = this.rows-1; row >= 0; row--) {
      this.feed(c, row);
      c.sign[row] = this.random(OPENFLIP_MATRIX.marks.length);
    }
  }

  step(now) {
    let changed = false;
    for (const c of this.columns) {
      if (((now - c.due) | 0) < 0) continue;
      c.greenInk.copyWithin(1,0);
      c.glow.copyWithin(1,0);
      this.feed(c, 0);
      const count = OPENFLIP_MATRIX.marks.length;
      if (this.falling) c.sign.copyWithin(1,0);
      const next = this.random(count);
      for (let row = 0; row < this.rows; row++) {
        if (this.falling ? row === 0 : c.greenInk[row] < PhoneRain.heads)
          c.sign[row] = (next + row) % count;
      }
      if (!this.random(5)) {
        // Give a nearly black tail one more chance to turn a visible
        // midstream letter. One random draw keeps the rain timing intact.
        const pair = this.random(this.rows * this.rows);
        let row = pair % this.rows;
        if (c.glow[row] && c.greenInk[row] >= PhoneRain.heads) {
          const other = Math.floor(pair / this.rows);
          if (c.greenInk[row] === PhoneRain.clockInk-1 && c.glow[other] &&
              c.greenInk[other] > PhoneRain.heads && c.greenInk[other] < PhoneRain.heads+3)
            row = other;
          c.sign[row] = (c.sign[row] + 1 + this.random(count-1)) % count;
        }
      }
      c.due = (c.due + c.period) >>> 0;
      if (((now - c.due) | 0) >= 0) c.due = (now + c.period) >>> 0;
      changed = true;
    }
    return changed;
  }

  // Emphasise occupied cells only. Dim the space inside each numeral.
  drawHome(ctx, time, cover = false) {
    const {marks, digits, ink} = OPENFLIP_MATRIX;
    const offsets = [2,8,0,17,23];
    if (!this.tile) {
      this.tile = document.createElement('canvas');
      this.tile.width = marks.length * 8;
      this.tile.height = ink.length * 10;
      const pen = this.tile.getContext('2d');
      ink.forEach((colour, kind) => {
        const phase = kind - PhoneRain.clockInk;
        const head = kind < PhoneRain.heads || (phase >= 0 && phase < PhoneRain.heads);
        // Bake the short pulse into the glyph atlas, staying inside its cell.
        if (phase >= 0 && phase < PhoneRain.heads+6) {
          const edge = head ? PhoneRain.heads : PhoneRain.heads+1+Math.floor((phase-PhoneRain.heads)/2);
          pen.fillStyle = '#' + ink[edge];
          marks.forEach((mark, i) => mark.forEach((bits, y) => {
            for (let x = 0; x < 5; x++) if (bits & (16 >> x)) {
              pen.fillRect(i*8+x, 10*kind+1+y, 4, head ? 2 : 1);
              pen.fillRect(i*8+1+x, 10*kind+y, 2, head ? 4 : 3);
            }
          }));
        }
        pen.fillStyle = '#' + colour;
        marks.forEach((mark, i) => mark.forEach((bits, y) => {
          for (let x = 0; x < 5; x++) if (bits & (16 >> x))
            pen.fillRect(i*8+1+x, 10*kind+1+y, kind >= PhoneRain.clockInk ? 2 : 1, head ? 2 : 1);
        }));
      });
    }
    ctx.clearRect(0, 0, 240, 320);
    const base = cover ? 14 : 15, drip = this.drip;
    for (let col = 0; col < 30; col++) {
      const c = this.columns[col];
      const rows = cover ? 24 : 26;
      if (drip.col === col && (base !== drip.base || this.falling || c.greenInk[base] < PhoneRain.heads))
        drip.col = -1;
      const index = col < 8 ? 0 : col < 14 ? 1 : col < 23 ? 3 : 4;
      const x = col - offsets[index];
      const digit = time && x >= 0 && x < 5 ? digits[Number(time[index])] : null;
      const bit = 16 >> x;
      if (time && drip.col < 0 && !this.falling && ((this.moved - drip.born) >>> 0) >= 1100 &&
          c.greenInk[base+7] < PhoneRain.heads && digit && (digit[6] & digit[5] & bit)) {
        const count = digit[4] & bit ? 3 : 2;
        Object.assign(drip, {col, base, count, peak:c.greenInk[base+7], born:this.moved,
          signs:[c.sign[base],c.sign[base-1],c.sign[base-2]]});
      }
      const age = Math.floor(((this.moved - drip.born) >>> 0) / FullRain.frameMs);
      const active = time && drip.col === col;
      const tip = active && age < PhoneRain.dripPath.length ? base + PhoneRain.dripPath[age] : -1;
      for (let row = 0; row < rows; row++) {
        if (!c.glow[row]) continue;
        let kind = c.greenInk[row], sign = c.sign[row];
        const y = row - (base-6);
        if (time && y >= 0 && y < 7) {
          if (col === 14 || col === 15) {
            if (y === 2 || y === 4) kind = c.glow[row];
          } else if (digit) {
            if (digit[y] & bit) kind = c.glow[row];
            else if (kind >= PhoneRain.heads && x > 0 && x < 4 && y > 0 && y < 6)
              kind = Math.min(PhoneRain.clockInk-1, kind+3);
          }
        }
        const behind = tip-row, source = base-row;
        if (active && behind >= 0 && behind < drip.count) {
          sign = drip.signs[behind];
          kind = PhoneRain.clockInk + (behind === 0 ? drip.peak : behind === 1 ? 5 : 12);
        } else if (active && source >= 0 && source < drip.count && c.greenInk[row] >= PhoneRain.heads &&
                   c.glow[row] >= PhoneRain.clockInk+PhoneRain.heads+2) {
          const fade = age - 2*(drip.count-source);
          if (fade < 0 || fade >= 4) continue;
          sign = drip.signs[source];
          kind = fade < 3 ? ink.length-3+fade : PhoneRain.heads+3;
        } else if (active && row > base && behind >= drip.count && behind < drip.count+2 && kind >= PhoneRain.heads) {
          kind = PhoneRain.heads + behind-drip.count;
        }
        ctx.drawImage(this.tile, sign*8, kind*10, 8, 10,
          col*8, (cover ? 0 : 28) + row*10, 8, 10);
      }
    }
  }
}
