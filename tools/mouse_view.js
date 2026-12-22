'use strict';

// Mouse preview uses the same captured rows for both paths. The host never sends
// mouse reports. Live mode follows the device clock and replay uses a local clock.
function initMouseView() {
  const base = EncoderSim.defaults;
  const presets = [
    {...base},
    {...base, filter:'raw', mode:'direct'},
    {...base, filter:'stable', stableUs:500, guardUs:800, mode:'direct'},
    {...base, filter:'integrator', sampleUs:50, threshold:8, guardUs:800, mode:'direct'},
    EncoderSim.uniform,
    EncoderSim.firmware
  ];
  const labels = {
    pio:'按原机约 1.82–3.03 ms 的采样间隔解码。可调定时器相位，观察对插值输出的影响。',
    raw:'直接解码每次 A/B 变化。把反向抵消设为 0，可查看未去抖的输出。',
    stable:'A/B 组合状态保持足够长才接受。时间过长会漏掉快速转动时的有效边沿。',
    integrator:'A、B 分别按周期积分，达到上下限才改变电平。增大周期或级数都会增加延迟。',
    contact:'低脉冲达到最短时间才算闭合。填补导通中的短暂断开，按各轴补偿时间延迟输出。运动中首次反向等下一步确认，超时则保留。'
  };
  const fields = [
    ['stableUs','稳定时间 µs',0,6000,10,'stable'],
    ['sampleUs','积分周期 µs',10,250,10,'integrator'],
    ['threshold','积分级数',1,32,1,'integrator'],
    ['closeXUs','X 补偿 µs',0,25000,100,'contact'],
    ['closeYUs','Y 补偿 µs',0,25000,100,'contact'],
    ['pulseUs','最短脉冲 µs',0,500,5,'contact'],
    ['reverseUs','换向确认 µs',0,35000,100,'contact'],
    ['guardUs','反向抵消 µs',0,8000,10],
    ['phaseUs','定时相位 µs',0,999,1],
    ['mouseGainX','X 每步计数',1,120,1],
    ['mouseGainY','Y 每步计数',1,120,1],
    ['gain','基础灵敏度',1,12,1],
    ['smooth','平滑除数',1,20,1],
    ['multiplier','鼠标倍率',1,5,1]
  ];
  let options = {...EncoderSim.uniform};
  try {
    const stored = JSON.parse(localStorage.getItem('phac-tune-2'));
    const saved = stored && {...base, ...stored};
    if (saved?.mode === 'v123') saved.mode = 'v120final';
    if (saved && Object.hasOwn(labels,saved.filter) && ['v1','v11','direct','v120final'].includes(saved.mode)
        && fields.every(([k,,min,max])=>Number.isInteger(saved[k])&&saved[k]>=min&&saved[k]<=max)
        && ['invertX','invertY'].every(k=>typeof saved[k]==='boolean')) options=saved;
  } catch {}
  let input=[], name='', lastRows, original, adjusted, origin=0, finish=0, now=0;
  let graph=false, compare=true, playing=false, tracking=false;
  let clock=0, clockAt=0, wall=0, raf=0, keepAfter=0, pending=0, truncated=false;
  const signed=v=>(v>0?'+':'')+fmt(v);

  function setup(){
    fields.forEach(([key,text,min,max,step,filter])=>{
      const label=document.createElement('div');
      label.className='field';
      label.id='row-'+key;
      label.innerHTML='<span>'+text+'</span>';
      for(const type of ['range','number']){
        const el=document.createElement('input');
        el.type=type;el.min=min;el.max=max;el.step=step;
        el.id=type+'-'+key;
        el.setAttribute('aria-label',text+(type==='range'?' 滑块':' 数值'));
        el.oninput=()=>{
          const value=el.valueAsNumber;
          if(!Number.isInteger(value)||value<min||value>max)return;
          options[key]=value;
          $((type==='range'?'number':'range')+'-'+key).value=value;
          changed()
        };
        el.onchange=()=>{el.value=options[key]};
        label.append(el)
      }
      $(filter||key==='guardUs'?'filterInputs':'mouseInputs').append(label)
    });
    $('filter').onchange=e=>{options.filter=e.target.value;changed()};
    $('modeSelect').onchange=e=>{options.mode=e.target.value;changed()};
    for(const key of ['invertX','invertY'])$(key).onchange=e=>{options[key]=e.target.checked;changed()};
    $('compare').onchange=e=>{compare=e.target.checked;render()};
    Array.from($('presets').children).forEach((b,i)=>{
      b.onclick=()=>{options={...presets[i]};sync();changed()}
    });
    $('saveTune').onclick=()=>{
      const a=document.createElement('a');
      a.href=URL.createObjectURL(new Blob([JSON.stringify(options,null,2)],{type:'application/json'}));
      a.download='PHAC-'+options.filter+'.json';a.click();setTimeout(()=>URL.revokeObjectURL(a.href),2000)
    };
    $('play').onclick=()=>{
      if(name==='live'&&!tracking){
        tracking=true;playing=false;lastRows=null;
        if(snapshot)update(rows,source,snapshot,false);
      }else if(name==='live'){
        tracking=false;render();
      }else{
        if(now>=finish)now=origin;
        playing=!playing;wall=performance.now();render();animate()
      }
    };
    $('seek').oninput=()=>{
      tracking=playing=false;
      now=origin+(finish-origin)*Number($('seek').value)/10000;render()
    };
    $('resetMouse').onclick=()=>{
      playing=false;
      if(name==='live'){
        keepAfter=snapshot?.us||0;tracking=true;lastRows=null;truncated=false;
        if(snapshot)update(rows,source,snapshot,false)
      }else{now=origin;render()}
    };
    $('xy').onclick=()=>{graph=false;render()};
    $('timeGraph').onclick=()=>{graph=true;render()};
    $('exitClip').onclick=()=>{if(snapshot)update(rows,source,snapshot,true)};
    window.addEventListener('resize',render);
    sync();describe()
  }
  function sync(){
    for(const [k] of fields)for(const type of ['range','number'])$(type+'-'+k).value=options[k];
    $('filter').value=options.filter;$('modeSelect').value=options.mode;
    for(const key of ['invertX','invertY'])$(key).checked=options[key]
  }
  function describe(){
    for(const [k,,,,,filter] of fields)$('row-'+k).hidden=!!filter&&filter!==options.filter;
    const release = options.mode==='v120final';
    $('row-phaseUs').hidden=release || options.mode==='direct';
    for(const key of ['gain','smooth','multiplier','guardUs']) $('row-'+key).hidden=release;
    for(const key of ['mouseGainX','mouseGainY']) $('row-'+key).hidden=!release;
    $('hint').textContent=labels[options.filter]+(!release&&options.guardUs?' 抵消窗口内成对撤销相反步。':'');
    Array.from($('presets').children).forEach((b,i)=>b.classList.toggle('active',
      Object.keys(presets[i]).every(k=>presets[i][k]===options[k])))
  }
  function changed(){
    describe();
    try{localStorage.setItem('phac-tune-2',JSON.stringify(options))}catch{}
    if(!pending)pending=requestAnimationFrame(()=>{
      pending=0;
      if(input.length){
        const atEnd=now===finish;
        adjusted=EncoderSim.run(input,options);updateFinish();
        now=atEnd ? finish : clamp(now,origin,finish);
        render()
      }
    })
  }

  function updateFinish(){
    finish=Math.max(input.at(-1)[0]+100000,
      original.points.at(-1)?.[0] ?? 0, adjusted.points.at(-1)?.[0] ?? 0)
  }
  // Use a fixed origin until reset. A sliding origin would create false
  // reversals as old steps aged out of the displayed motion.
  function update(data,kind,s,first){
    if(name==='clip'&&!first)return;
    if(first||name!==kind){
      name=kind;keepAfter=0;lastRows=null;playing=false;tracking=kind==='live';truncated=false
    }
    if(kind==='live'&&!tracking)return;
    clock=s.us;clockAt=performance.now();
    if(lastRows===data)return;
    lastRows=data;
    let from=0;
    while(from+1<data.length&&data[from+1][0]<=keepAfter)from++;
    if(kind==='live'&&data.length-from>100000){
      from=data.length-50000;keepAfter=data[from][0];truncated=true
    }
    input=data.slice(from);
    if(input.length>1){
      const t=input[1][0];input[0]=[Math.max(input[0][0],t-10000),...input[0].slice(1)];
    }else if(!input.length)input=[[0,0,0,0]];
    original=EncoderSim.run(input,base);
    adjusted=EncoderSim.run(input,options);
    origin=input[0][0];updateFinish();
    now=kind==='live'?clamp(clock-50000,origin,finish):finish;
    render();animate()
  }
  function animate(){
    if(raf||(!playing&&!tracking))return;
    raf=requestAnimationFrame(t=>{
      raf=0;
      if(playing){
        now=Math.min(finish,now+Math.max(0,t-wall)*1000*Number($('speed').value));wall=t;
        if(now>=finish)playing=false
      }else if(tracking)now=clamp(clock+Math.max(0,t-clockAt)*1000-50000,origin,finish);
      else return;
      render();
      if(now<finish)animate()
    })
  }
  function drawPath(c,points,tone,ref,toXY){
    let last=[origin,0,0];
    c.strokeStyle=tone;c.fillStyle=tone;c.lineWidth=ref?1.5:2;
    c.setLineDash(ref?[5,4]:[]);c.beginPath();c.moveTo(...toXY(last));
    for(const p of points){
      if(p[0]>now)break;
      if(graph)c.lineTo(...toXY([p[0],last[1],last[2]]));
      c.lineTo(...toXY(p));last=p
    }
    const tip=toXY([now,last[1],last[2]]);
    if(graph)c.lineTo(...tip);
    c.stroke();c.setLineDash([]);
    c.beginPath();c.arc(...tip,ref?7:4,0,2*Math.PI);ref?c.stroke():c.fill();
    return last
  }
  function render(){
    if(!adjusted)return;
    const live=name==='live',ready=input.length>1;
    $('play').textContent=live?(tracking?'定格':'继续实时'):(playing?'暂停':now>=finish?'回放':'播放');
    $('resetMouse').textContent=live?'归零':'回起点';
    $('play').disabled=!ready&&!live;$('speed').hidden=live;
    $('seek').disabled=!ready;$('seek').value=Math.round((now-origin)/(finish-origin)*10000);
    $('elapsed').textContent=((now-origin)/1e6).toFixed(3)+' s';
    $('xy').classList.toggle('active',!graph);$('timeGraph').classList.toggle('active',graph);
    $('exitClip').hidden=name!=='clip';
    $('simMode').textContent=!ready?'等待旋转':live?(tracking?'实时模拟':'已定格'):name==='clip'?'波形片段':'记录模拟';
    const [c,w,h]=frame($('mouse'));
    const paths=compare?[[original,'#ffbd75',true],[adjusted,'#62dfca',false]]:[[adjusted,'#62dfca',false]];
    let mx=16,my=16;
    for(const [result] of paths){
      for(const p of result.points){mx=Math.max(mx,Math.abs(p[1]));my=Math.max(my,Math.abs(p[2]))}
    }
    const unit=Math.min((w/2-25)/mx,(h/2-30)/my,2);
    const ox=w/2,oy=h/2;
    const hair=(x,y,u,v,ink)=>{c.strokeStyle=ink;c.lineWidth=1;c.beginPath();c.moveTo(x,y);c.lineTo(u,v);c.stroke()};
    c.textAlign='left';c.font='12px Consolas, monospace';
    if(graph){
      for(let i=1;i<10;i++)hair(i*w/10,0,i*w/10,h,'#21292f');
      for(const yy of [h/4,3*h/4])hair(0,yy,w,yy,'#3c4850');
      hair(0,h/2,w,h/2,'#303940');
      c.fillStyle='#a4b2bc';c.fillText('X   ±'+mx,12,18);c.fillText('Y   ±'+my,12,h/2+18)
    }else{
      const grid=32;
      for(let x=ox%grid;x<w;x+=grid)hair(x,0,x,h,'#20272c');
      for(let y=oy%grid;y<h;y+=grid)hair(0,y,w,y,'#20272c');
      hair(ox,0,ox,h,'#434e56');hair(0,oy,w,oy,'#434e56');
      c.fillStyle='#a4b2bc';c.fillText('+X',w-24,oy-8);c.fillText('+Y',ox+7,h-10);
      c.fillText('1 格 ≈ '+fmt(Math.round(grid/unit))+' counts',12,20);
      c.beginPath();c.arc(ox,oy,3,0,2*Math.PI);c.fill()
    }
    const lines=['方案','X 位移','Y 位移','换向','双位'].map((t,i)=>'<span class="muted '+(i?'':'name')+'">'+t+'</span>');
    for(const [result,tone,ref] of paths){
      let last;
      if(graph){
        for(const axis of [1,2]){
          last=drawPath(c,result.points,tone,ref,p=>[
            14+(w-28)*(p[0]-origin)/(finish-origin),
            (axis===1?h/4:3*h/4)-p[axis]*(h/4-16)/(axis===1?mx:my)])
        }
      }else last=drawPath(c,result.points,tone,ref,p=>[ox+p[1]*unit,oy+p[2]*unit]);
      const sum=k=>fmt(result.axes[0][k]+result.axes[1][k]);
      lines.push('<span class="name '+(ref?'baseline':'current')+'">'+(ref?'○ 原机':'● 调参')+'</span>',
        ...[signed(last[1]),signed(last[2]),sum('reverse'),sum('invalid')].map(v=>'<span>'+v+'</span>'))
    }
    if(!ready){
      c.fillStyle='#aeb9c2';c.textAlign='center';c.fillText(live?'转动旋钮查看轨迹':'没有有效变化',ox,oy+36)
    }
    $('simStats').innerHTML=lines.join('');
    const drops=adjusted.axes.reduce((s,a)=>s+a.cleared+a.full,0);
    $('explain').textContent=(truncated?'已自动分段。':'')+'位移单位为鼠标报告计数。整段 '+fmt(Math.max(input.length-1,0))+' 次变化，换向和双位为整段统计。'+
      (options.mode==='v120final'?'1.2.0_final 按每步计数平滑，限幅后保留余量。':options.mode==='direct'?'直接输出不经过插值队列。':'调参后丢弃 '+fmt(drops)+' 个插值事件。')
  }
  setup();
  return {update,clip:data=>update(data,'clip',{us:data.at(-1)[0]},true)}
}
