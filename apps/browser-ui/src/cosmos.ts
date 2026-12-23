// A fixed seed and periodic noise keep the two independent sidebar renderers
// aligned. The density field is shared across palette changes in each document.
const width = 1280, height = 1024;
const cols = 320, rows = 256;
function randomSequence() {
  let seed = 0x59ac23;
  return () => ((seed = (Math.imul(seed,1664525)+1013904223) >>> 0) / 4294967296);
}

function makeClouds() {
  const random = randomSequence();
  const grid = Float32Array.from({length:256*256},random);
  const smooth = (v:number)=>v*v*(3-2*v);
  const mix = (a:number,b:number,f:number)=>a+(b-a)*f;
  function noise(u:number,v:number,n:number) {
    const x = u*n, y = v*n, i = Math.floor(x), j = Math.floor(y);
    const f = smooth(x-i);
    const at = (a:number,b:number)=>grid[(a&(n-1))+256*(b&(n-1))];
    return mix(mix(at(i,j),at(i+1,j),f),mix(at(i,j+1),at(i+1,j+1),f),smooth(y-j));
  }
  const field = new Uint8ClampedArray(cols*rows*2);
  for (let y=0;y<rows;y++) for (let x=0;x<cols;x++) {
    const u=x/cols, v=y/rows;
    const warp=noise(u,v,4)-.5;
    const a=u+warp*.17, b=v+noise(v,u,8)*.065;
    let mist=0;
    for (let n=4;n<=128;n*=2) mist+=(noise(a,b,n)-.5)/Math.sqrt(n);
    const band=Math.sin(Math.PI*(u+v+.22+warp*.42+mist*.24));
    const lane=Math.exp(-band*band*5);
    const density=lane*Math.max(0,.48+mist*1.7);
    const index=(y*cols+x)*2;
    field[index]=Math.min(105,90*density);
    field[index+1]=255*noise(a,b,4);
  }
  return field;
}

let clouds:Uint8ClampedArray | undefined;
/** One 1280 x 1024 tile; |scale| draws it smaller (editor previews) or larger. */
export function cosmosTile(hue:number,dark:boolean,scale=1) {
  const canvas=document.createElement('canvas');
  canvas.width=Math.max(1,Math.round(width*scale));canvas.height=Math.max(1,Math.round(height*scale));
  const ctx=canvas.getContext('2d')!;
  ctx.scale(scale,scale);
  const mist=document.createElement('canvas');
  mist.width=cols;mist.height=rows;
  const brush=mist.getContext('2d')!;
  const pixels=brush.createImageData(cols,rows);
  const tint=(angle:number)=>{
    brush.fillStyle=`hsl(${angle} 90% ${dark?65:35}%)`;
    brush.fillRect(0,0,1,1);
    return brush.getImageData(0,0,1,1).data;
  };
  const violet=tint(hue+24),blue=tint(hue-52);
  const field=clouds??=makeClouds();
  for(let i=0;i<field.length;i+=2){
    const weight=field[i+1]/255;
    for(let c=0;c<3;c++)pixels.data[i*2+c]=violet[c]+(blue[c]-violet[c])*weight;
    pixels.data[i*2+3]=field[i];
  }
  brush.putImageData(pixels,0,0);
  ctx.drawImage(mist,0,0,width,height);
  const random=randomSequence();
  for(let i=0;i<3400;i++){
    const x=random()*width,y=random()*height;
    const bright=Math.pow(random(),7);
    const radius=.38+.72*bright;
    const warm=random()<.18;
    const color=dark ? (warm?'255,220,182':'213,230,255') : '55,46,100';
    if(bright>.88){
      const spread=3+5*(bright-.88)/.12;
      const halo=ctx.createRadialGradient(x,y,0,x,y,spread);
      halo.addColorStop(0,`rgba(${color},.5)`);
      halo.addColorStop(.35,`rgba(${color},.12)`);
      halo.addColorStop(1,`rgba(${color},0)`);
      ctx.fillStyle=halo;
      ctx.fillRect(x-spread,y-spread,2*spread,2*spread);
    }
    ctx.fillStyle=`rgba(${color},${.28+.67*bright})`;
    ctx.beginPath();ctx.arc(x,y,radius,0,Math.PI*2);ctx.fill();
  }
  // Dusty groups of faint stars, concentrated in the nebula.
  ctx.fillStyle=dark?'#dde8ff':'#352855';
  for(let i=0;i<60;i++){
    const x=random()*width,y=random()*height;
    const density=field[2*(Math.floor(y/4)*cols+Math.floor(x/4))];
    for(let j=0;j<density*1.4;j++){
      const a=random()*Math.PI*2,r=6+random()**2*55;
      ctx.globalAlpha=.12+random()*.4;
      ctx.fillRect(x+Math.cos(a)*r,y+Math.sin(a)*r,.8,.8);
    }
  }
  return canvas;
}
