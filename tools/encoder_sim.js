// Offline GPIO -> quadrature -> ec11.c callbacks -> virtual mouse frames.
// No device or browser input APIs. All times are absolute microseconds.
(function () {
  "use strict";
  const defaults = Object.freeze({
    filter: "pio", stableUs: 500, sampleUs: 50, threshold: 8, guardUs: 0,
    mode: "v1", gain: 5, smooth: 6, multiplier: 2, mouseGainX:60, mouseGainY:60,
    invertX: false, invertY: true, phaseUs: 0,
    closeXUs: 5000, closeYUs: 18000, pulseUs: 25, reverseUs: 0
  });
  const firmware = Object.freeze({...defaults, filter:"contact", mode:"v120final", closeXUs:1000, closeYUs:1000});
  const uniform = Object.freeze({...firmware, closeXUs:5000, closeYUs:18000, reverseUs:25000});
  // Previous BA * 4 + current BA. See ec11.pio and replay_pio.py.
  const STEP = [0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0];
  // 与 modules/encoder/contact.c 的 BURST_US、FAST_EDGE_MIN_US 保持同步。
  const BURST_US = 600;
  const FAST_EDGE_MIN_US = 600;
  const CYCLES = [7,8,10,7, 10,7,7,8, 8,7,7,10, 7,10,7,6];
  const TICK = 30319; // 0.01 us units, original RP2040 divider
  const V1 = Array(6).fill(1000);
  const V11 = [61,425,1242,2518,4159,6000,7840,9481,10757,11574,11938,12000];
  const align = (time, period, phase = 0) => Math.ceil((time - phase) / period) * period + phase;

  // Active-low contacts. Reject short low pulses, then bridge open gaps on
  // each pin. Delay both edges equally so their quadrature order is preserved.
  function contacts(rows, first, end, axis, stop, o, emit) {
    const gap = axis === 1 ? o.closeXUs : o.closeYUs;
    const delay = gap + o.pulseUs;
    const changes = [];
    for (const mask of [1, 2]) {
      let low = !(rows[first][axis] & mask), from = rows[first][0];
      let atStart = low, release = -1, fast = false;
      let prev = rows[first][axis], history = [], clean = 0;
      const groups = [];
      let sameDirection = 0;
      for (let i = first+1; i <= end; i++) {
        const t = i < end ? rows[i][0] : stop;
        const state = i < end ? rows[i][axis] : prev;
        if (i < end && prev === state) continue;
        if (i < end) {
          const step = STEP[prev * 4 + state];
          const last = history.at(-1);
          // Same-pin bounce affects direction evidence only. Keep the actual
          // edges for pulse rejection and for the open-contact gap below.
          if (o.mode === "v120final" && gap > BURST_US) {
            const changed = prev ^ state, group = groups.at(-1);
            if (group && changed === group.pinMask && t-group.t <= BURST_US) {
              group.d = group.d ? 0 : step;
              if (group.bounced && !group.d) sameDirection = 0;
              group.bounced = true;
            } else {
              if (!step) sameDirection = 0;
              else if (!last || t-last[0] >= 100000) sameDirection = 8;
              else if (!group.d || t-group.t < BURST_US) sameDirection = 0;
              else if (sameDirection < 8) sameDirection = group.d === step ? sameDirection+1 : 0;
              groups.push({t, pinMask:changed, d:step, bounced:false});
              if (groups.length > 3) groups.shift();
            }
          }
          if (!step) clean = 0;
          else if (!last || t-last[0] >= 100000) clean = 8;
          else if (t-last[0] < o.pulseUs || (clean < 8 && last[1] !== step)) clean = 0;
          else clean = Math.min(8, clean+1);
          history.push([t, step]);
          if (history.length > 4) history.shift();
        }
        prev = state;
        if (!low && !(state & mask)) {
          low = true;
          from = t;
          // Don't fill a short high interval that contains a clean, fast
          // quadrature sequence. There must be one edge on the other pin.
          fast = false;
          if (release >= 0 && history.length >= 3 && history.at(-3)[0] === changes[release][0]) {
            const [a,d] = history.at(-3), [b,e] = history.at(-2), [c,f] = history.at(-1);
            const initial = history.length === 3 || a-history[0][0] >= 2*gap;
            const prior = initial ? b-a : a-history[0][0];
            const small = Math.min(prior,b-a,c-b), large = Math.max(prior,b-a,c-b);
            fast = d && d === e && e === f && (
              (o.mode === "v120final" && clean === 8) ||
              ((initial || history[0][1] === d) && small >= 300 && large <= 3*small));
          }
          if (!fast && release >= 0 && sameDirection === 8 && groups.length === 3) {
            const [a,b,c] = groups, offset = changes[release][0]-a.t;
            const small = Math.min(b.t-a.t,c.t-b.t), large = Math.max(b.t-a.t,c.t-b.t);
            fast = (a.bounced || b.bounced || c.bounced) && a.d && a.d === b.d && b.d === c.d &&
              offset >= 0 && offset <= BURST_US && small >= FAST_EDGE_MIN_US && large <= 3*small;
          }
        } else if (low && ((state & mask) || i === end)) {
          low = false;
          if (!atStart && t-from < o.pulseUs) continue;
          if (!fast && release >= 0 && from-changes[release][0] < gap) {
            changes[release][1] = 0;
          } else if (!atStart) {
            changes.push([from,mask]);
          }
          atStart = false;
          if (i < end) release = changes.push([t,mask])-1;
        }
      }
    }
    changes.sort((a,b)=>a[0]-b[0]);
    let pins = rows[first][axis];
    for (let i=0; i<changes.length;) {
      const t=changes[i][0];
      let mask=0;
      do { mask ^= changes[i++][1]; } while (i<changes.length && changes[i][0]===t);
      if (mask && t+delay < stop) emit(t+delay, pins ^= mask);
    }
  }

  // Consume constant pin intervals [start, until). Skip idle samples in bulk.
  function filter(rows, first, end, axis, stop, o, emit) {
    if (o.filter === "contact") return contacts(rows, first, end, axis, stop, o, emit);
    let pins = rows[first][axis], start = rows[first][0], state = pins;
    const period = o.sampleUs, limit = o.threshold;
    let a = (pins & 1) * limit, b = (pins >> 1) * limit;
    let tick = align(start, period);
    let pio = align(start * 100, CYCLES[5 * pins] * TICK);
    for (let i = first + 1; i <= end; ++i) {
      if (i < end && rows[i][axis] === pins) continue;
      const until = i === end ? stop : rows[i][0];
      if (o.filter === "pio") {
        if (pio < until * 100) {
          const n = CYCLES[state * 4 + pins];
          // PUSH precedes the next IN by two instructions. Assume the CPU
          // sees every PUSH, without extra delays from the other axis.
          if (pins !== state) emit(Math.floor((pio + (n - 2) * TICK) / 100), pins);
          state = pins;
          pio += n * TICK;
          const idle = CYCLES[5 * pins] * TICK;
          if (pio < until * 100) pio += Math.ceil((until * 100 - pio) / idle) * idle;
        }
      } else if (o.filter === "integrator") {
        const steps = Math.ceil((until - tick) / period);
        if (steps > 0) {
          // Two saturating counters. Latch each channel only at a rail.
          const targetA = pins & 1, targetB = pins & 2;
          const ta = (state ^ pins) & 1 ? (targetA ? limit - a : a) : Infinity;
          const tb = (state ^ pins) & 2 ? (targetB ? limit - b : b) : Infinity;
          if (ta < tb && ta <= steps) emit(tick + (ta - 1) * period, state ^= 1);
          if (tb < ta && tb <= steps) emit(tick + (tb - 1) * period, state ^= 2);
          if (Math.max(ta, tb) <= steps) emit(tick + (Math.max(ta, tb) - 1) * period, state = pins);
          a = targetA ? Math.min(limit, a + steps) : Math.max(0, a - steps);
          b = targetB ? Math.min(limit, b + steps) : Math.max(0, b - steps);
          tick += steps * period;
        }
      } else {
        const delay = o.filter === "stable" ? o.stableUs : 0;
        if (state !== pins && start + delay <= until) emit(start + delay, state = pins);
      }
      if (i < end) {
        pins = rows[i][axis];
        start = until;
      }
    }
  }

  function segment(rows, first, end, axis, stop, o, stats, frames) {
    const release = o.mode === "v120final";
    const sensitivity = release ? (axis === 1 ? o.mouseGainX : o.mouseGainY) : o.gain;
    const gain = (axis === 1 ? o.invertX : o.invertY) ? -sensitivity : sensitivity;
    let remaining = 0, frame = Infinity;
    function mouseBefore(until) {
      while (frame < until) {
        if (release) {
          // knob_output_tick/sent: round the scaled balance, clip, and
          // subtract only the counts that fit into the successful report.
          if (!remaining) { frame = Infinity; break; }
          const sent = Math.sign(remaining) * Math.min(127, Math.max(1, Math.round(Math.abs(remaining)/6)));
          remaining -= sent;
          frames.push([frame, sent]);
          frame += 1000;
          continue;
        }
        // Keep the legacy roundf dead zone in the comparison model. In the
        // tuned direct path, drain small integer remainders even at rest.
        const minimum = o.filter === "contact" && o.mode === "direct" ? 1 : 0;
        const q = Math.sign(remaining) * Math.max(minimum, Math.round(Math.abs(remaining) / o.smooth));
        if (Math.abs(remaining) < 1 || !q) {
          frame = Infinity;
          break;
        }
        remaining -= q;
        const delta = Math.max(-127, Math.min(127, Math.trunc(q * o.multiplier)));
        if (delta) frames.push([frame, delta]);
        frame += 1000;
      }
    }
    function callback(t, n) {
      mouseBefore(t);
      remaining += n * gain;
      if (frame === Infinity) frame = align(t, 1000);
    }

    const delays = o.mode === "v11" ? V11 : V1;
    const queue = new Float64Array(o.mode === "v11" ? 64 : 32);
    let head = 0, count = 0, next = 0, direction = 0, lastAccepted = -Infinity;
    function dispatch(before) {
      while (count) {
        const time = Math.max(next, align(queue[head], 1000, o.phaseUs));
        if (time >= before) return; // input wins a tie
        callback(time, direction);
        head = (head + 1) % queue.length;
        --count;
        next = time + 1000;
      }
    }
    function accept(t, step) {
      if (t >= stop) return;
      dispatch(t);
      lastAccepted = t;
      ++stats.accepted;
      stats.net += step;
      if (direction && direction !== step) {
        ++stats.reverse;
        stats.cleared += count;
        count = head = 0;
      }
      direction = step;
      if (release || o.mode === "direct") {
        callback(t, release ? step : step * 6);
        return;
      }
      const added = Math.min(queue.length - count, delays.length);
      stats.full += delays.length - added;
      for (let i = 0; i < added; ++i) queue[(head + count++) % queue.length] = t + delays[i];
    }

    let previous = rows[first][axis], pending = 0, deadline = 0;
    filter(rows, first, end, axis, stop, o, (t, state) => {
      if (state === previous || t >= stop) return;
      const step = STEP[4 * previous + state];
      previous = state;
      if (pending) {
        const saved = pending;
        pending = 0;
        if (step === -saved && t <= deadline) return;
        accept(Math.min(deadline, t), saved);
      }
      // Only defer a possible reversal during motion. A fresh start after a
      // pause does not need a second edge. A sustained reversal keeps both.
      const wait = o.filter === "contact" && step === -direction && t-lastAccepted <= o.reverseUs
        ? Math.max(o.guardUs, o.reverseUs) : o.guardUs;
      if (!step) ++stats.invalid;
      else if (!wait) accept(t, step);
      else {
        pending = step;
        deadline = t + wait;
      }
    });
    if (pending) accept(deadline, pending);
    dispatch(stop);
    mouseBefore(stop);
  }

  function run(rows, options) {
    const o = Object.assign({}, defaults, options);
    for (const key of ["sampleUs","threshold","stableUs","guardUs","phaseUs","closeXUs","closeYUs","pulseUs","reverseUs"]) {
      o[key] = Math.max(key === "sampleUs" || key === "threshold" ? 1 : 0, Math.round(o[key]) || 0);
    }
    o.phaseUs = Math.min(o.phaseUs, 999);
    o.smooth = Math.max(1, Number(o.smooth) || 1);
    if (o.mode === "v120final") {
      for (const key of ["mouseGainX","mouseGainY"]) {
        o[key] = Math.max(1, Math.min(120, Math.round(o[key]) || 60));
      }
      o.guardUs = 0;
    }
    const axes = [0, 1].map(() => ({accepted:0, invalid:0, net:0, reverse:0, cleared:0, full:0}));
    const xs = [], ys = [], points = [];
    for (let first = 0, end; first < rows.length; first = end) {
      end = first + 1;
      while (end < rows.length && rows[end][3] === rows[first][3]) ++end;
      // Never infer transitions or carry filter/queue residue through a gap.
      const stop = Math.min(rows[end-1][0] + (o.mode === "v120final" ? 150001 + (end-first)*1000 : 100001), end < rows.length ? rows[end][0] : Infinity);
      segment(rows, first, end, 1, stop, o, axes[0], xs);
      segment(rows, first, end, 2, stop, o, axes[1], ys);
    }
    let i = 0, j = 0, x = 0, y = 0;
    while (i < xs.length || j < ys.length) {
      const t = Math.min(i < xs.length ? xs[i][0] : Infinity, j < ys.length ? ys[j][0] : Infinity);
      if (i < xs.length && xs[i][0] === t) x += xs[i++][1];
      if (j < ys.length && ys[j][0] === t) y += ys[j++][1];
      points.push([t, x, y]);
    }
    return {points, axes};
  }

  const api = {defaults, uniform, firmware, run};
  if (typeof module !== "undefined" && module.exports) module.exports = api;
  if (typeof window !== "undefined") window.EncoderSim = api;
})();
