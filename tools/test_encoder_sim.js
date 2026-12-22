"use strict";

// node tools/test_encoder_sim.js
const assert = require("node:assert/strict");
const {readFileSync} = require("node:fs");
const vm = require("node:vm");
const sim = require("./encoder_sim.js");
const {run} = sim;
const browser = {window: {}};
vm.runInNewContext(readFileSync(require.resolve("./encoder_sim.js"), "utf8"), browser);
const raw = {filter: "raw"};
const counted = {filter: "raw", smooth: 1, gain: 1, multiplier: 1};
const direct = {...counted, mode: "direct"};
const one = [[0,0,0,0], [100,2,2,0]];
const back = [...one, [2100,0,0,0]];
const last = result => result.points.at(-1)?.slice(1) ?? [0,0];

assert.equal(typeof browser.window.EncoderSim.run, "function");
assert.equal(JSON.stringify(browser.window.EncoderSim.run(one)), JSON.stringify(run(one)));
assert.equal(sim.defaults.mode, "v1");
assert.equal(sim.defaults.filter, "pio");
assert.deepEqual(run([]).points, []);
assert.deepEqual(run([[0,3,1,0], [20000,2,3,1]]).points, []);
assert.deepEqual(last(run(one)), [56,-56]);
assert.deepEqual(last(run(one, {...raw, mode:"v11"})), [116,-116]);
assert.deepEqual(last(run(one, {...raw, invertX:true, invertY:false})), [-56,56]);
assert.deepEqual(run(one, direct).points, [[1000,6,-6]]);
assert.deepEqual(run(one, {...direct, gain:100}).points, [[1000,127,-127]]);
assert.deepEqual(run([[0,0,0,0],[100,3,3,0]], raw).axes[0],
  {accepted:0, invalid:1, net:0, reverse:0, cleared:0, full:0});

// The two original C revisions were tested with mocked time and PIO count.
for (const [mode, cleared, delta] of [["v1",5,-46], ["v11",10,-96]]) {
  const result = run(back, {...raw, mode});
  assert.deepEqual(last(result), [delta,-delta]);
  assert.deepEqual(result.axes[0], {accepted:2, invalid:0, net:0, reverse:1, cleared, full:0});
  for (const dt of [12500,5000]) {
    const rows = [[0,0,0,0]];
    for (let i = 0; i < 80; ++i) rows.push([100 + dt*i, [2,3,1,0][i%4], 0, 0]);
    for (const phaseUs of [0,250]) {
      const expected = mode === "v1" ? (dt === 5000 ? 426 : 480)
        : (dt === 5000 ? (phaseUs === 0 ? 457 : 456) : 960);
      const r = run(rows, {...counted, mode, phaseUs});
      assert.equal(r.axes[0].accepted, 80);
      assert.equal(r.axes[0].full, 80 * (mode === "v1" ? 6 : 12) - expected);
      assert.deepEqual(last(r), [expected,0]);
    }
  }
}

// In 00 the next PIO IN is at 2122.33 us, so this 2 ms pulse is missed.
assert.deepEqual(run(back).points, []);
assert.equal(run(one, {...counted, filter:"pio"}).points[0][0], 6000);
assert.deepEqual(run(back, {...raw, guardUs:2000}).points, []);
assert.equal(run(back, {...raw, guardUs:1999}).axes[0].accepted, 2);
assert.deepEqual(run(back, {...raw, filter:"stable", stableUs:2001}).points, []);
assert.equal(run(back, {...raw, filter:"stable", stableUs:2000}).axes[0].accepted, 2);
assert.deepEqual(run(one, {...direct, filter:"stable", stableUs:1800}).points, [[2000,6,-6]]);

// Independent 100 us samples need three ticks at a rail to switch.
const integ = {...direct, filter:"integrator", sampleUs:100, threshold:3};
assert.equal(run([...one, [300,0,0,0]], integ).axes[0].accepted, 0);
assert.equal(run([...one, [301,0,0,0]], integ).axes[0].accepted, 2);
assert.equal(run([[0,0,0,0],[100,3,3,0]], integ).axes[0].invalid, 1);
assert.deepEqual(run([[0,0,0,0],[100,2,1,0],[200,3,3,0]], integ).points, [[1000,12,12]]);
assert.deepEqual(run([...one,[600,1,1,1]], raw).points, []);

// Wide idle intervals must skip samples, retain absolute timestamps and
// emit exactly one nonzero frame per millisecond even if both axes move.
for (const filter of ["pio", "raw", "stable", "integrator"]) {
  const rows = [[0,0,0,0], [1e12,2,2,0], [2e12,2,2,0]];
  const r = run(rows, {filter, sampleUs:1});
  assert.deepEqual(last(r), [56,-56]);
  let prev = [1e12 - 1,0,0];
  for (const point of r.points) {
    assert.ok(point[0] > prev[0] && point[0] % 1000 === 0);
    assert.ok(point[1] !== prev[1] || point[2] !== prev[2]);
    prev = point;
  }
}
// Active-low contact compensation. The open gap inside the pulse disappears,
// while the last release survives. The initial low glitch is too short.
const contact = {...sim.uniform, mode:"direct", gain:1, smooth:1, multiplier:1, reverseUs:0};
assert.deepEqual(last(run(one, sim.uniform)), [60,-60]);
const chatter = [[0,3,3,0],[50,2,2,0],[70,3,3,0],[2000,2,2,0],
                 [3000,3,3,0],[6000,2,2,0],[8000,3,3,0]];
assert.deepEqual(run(chatter, contact).points,
                 [[8000,-6,0],[14000,0,0],[21000,0,6],[27000,0,0]]);
assert.deepEqual(run(chatter.slice(0,3), contact).points, []);
assert.deepEqual(run([[0,3,3,0],[300,0,0,0]], contact).axes.map(a=>a.invalid),[1,1]);
assert.deepEqual(run([[0,3,3,0],[300,2,2,0],[310,3,3,1]], contact).points,[]);

// Clean high-speed motion must not be bridged as a broken contact. Cover
// either direction and all four initial states, then reverse after a pause.
const quadrature = [0,2,3,1];
const v120final = {...sim.firmware,closeXUs:0,closeYUs:0};
assert.deepEqual(run(one,v120final).points.slice(0,4).map(p=>p[1]),[10,18,25,31]);
assert.deepEqual(last(run(one,{...v120final,mouseGainX:37,mouseGainY:62})),[37,-62]);
const burst=Array.from({length:65},(_,i)=>[i*400,quadrature[i%4],0,0]);
assert.deepEqual(last(run(burst,v120final)),[3840,0]);
let clock = 0;
const uneven=Array.from({length:241},(_,i)=>{
  if(i) clock+=i%4===1 ? 28000 : 8504;
  return [clock,quadrature[i%4],0,0];
});
const restored=run(uneven,{...v120final,closeXUs:18000});
assert.deepEqual([restored.axes[0].net,restored.axes[0].reverse],[240,0]);
assert.deepEqual(last(restored),[14400,0]);
for (const dt of [625,1250,2500,5000,12500,20000]) {
  for (const d of [-1,1]) for (let start=0;start<4;start++) {
    const path=Array.from({length:161},(_,i)=>{
      const s=quadrature[(start+i*d)&3];
      return [i*dt,s,s,0];
    });
    const forward=run(path,sim.uniform);
    assert.deepEqual(forward.axes.map(a=>[a.net,a.reverse]),[[160*d,0],[160*d,0]]);
    const back=path.slice().reverse().map(([t,x,y])=>[320*dt+100000-t,x,y,0]);
    const both=run(path.concat(back),sim.uniform);
    assert.deepEqual(both.axes.map(a=>[a.net,a.reverse]),[[0,1],[0,1]]);
    if (dt>=5000) assert.deepEqual(last(both), [0,0]);
  }
}
// A short bounce at every edge must not hide a full quadrature sequence.
for (const dt of [12500,5000,2500,1250]) {
  for (const [a,b] of [[16,32],[80,200],[120,300]]) {
    for (const d of [-1,1]) for (let start=0;start<4;start++) {
      let t=0, prev=quadrature[start];
      const path=[[0,prev,prev,0]];
      for (let i=1;i<=240;i++) {
        const next=quadrature[(start+i*d)&3];
        t+=b===300 ? (prev&1 ? dt/2 : 3*dt/2) : dt;
        path.push([t,next,next,0],[t+a,prev,prev,0],[t+b,next,next,0]);
        prev=next;
      }
      for (const preset of [sim.firmware,sim.uniform]) {
        for (const axis of run(path,preset).axes)
          assert.deepEqual([axis.net,axis.accepted,axis.invalid],[240*d,240,0]);
      }
    }
  }
}
const bouncePath=(d,start,offsets,dt=1250)=>{
  let t=0, prev=quadrature[start], path=[[0,prev,prev,0]];
  for (let i=1;i<=240;i++) {
    const next=quadrature[(start+i*d+2400)&3];
    t+=dt;
    let state=next;
    path.push([t,state,state,0]);
    for (const offset of offsets) {
      state=state===next?prev:next;
      path.push([t+offset,state,state,0]);
    }
    prev=next;
  }
  return path;
};
// The grouping window is inclusive at 600 us; a return at 601 us must not
// recover a full turn. Multiple rebounds crossing the window also stay invalid.
for (const tail of [600,601]) for (const d of [-1,1]) for (let start=0;start<4;start++) {
  const axes=run(bouncePath(d,start,[120,tail]),sim.uniform).axes;
  if (tail===600) {
    for (const axis of axes) assert.deepEqual([axis.net,axis.accepted,axis.invalid],[240*d,240,0]);
  } else {
    for (const axis of axes) assert(Math.abs(axis.net)<10 && axis.accepted<10);
  }
}
for (const d of [-1,1]) {
  const axes=run(bouncePath(d,0,[120,300,600,650]),sim.uniform).axes;
  for (const axis of axes) assert.deepEqual([axis.net,axis.accepted,axis.invalid],[0,0,0]);
}
const singlePin=[[0,0,0,0]];
for (let i=1;i<=80;i++) {
  const t=i*1250, a=i&1;
  singlePin.push([t,a,a,0],[t+80,a^1,a^1,0],[t+200,a,a,0]);
}
assert.deepEqual(run(singlePin,sim.uniform).axes.map(a=>a.accepted),[0,0]);
const flip=[[0,3,3,0],[1000,1,1,0],[17000,3,3,0],[32000,1,1,0]];
assert.deepEqual(run(flip,sim.uniform).axes.map(a=>a.accepted),[1,1]);
assert.deepEqual(run(flip.slice(0,3),sim.uniform).axes.map(a=>a.net),[0,0]);
console.log("PASS: browser/Node, PIO, raw, stable, integrator, contact, reversal, HID, gaps and idle");
