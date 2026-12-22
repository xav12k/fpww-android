var CUR='';

var H={
 ngon:function(cx,cy,r,n,rot){var p=[];for(var i=0;i<n;i++){var a=(rot||0)+i*2*Math.PI/n-Math.PI/2;p.push((cx+r*Math.cos(a)).toFixed(1)+' '+(cy+r*Math.sin(a)).toFixed(1))}return 'M'+p.join(' L')+' Z'},
 star:function(cx,cy,ro,ri,n,rot){var p=[];for(var i=0;i<n*2;i++){var r=i%2?ri:ro,a=(rot||0)+i*Math.PI/n-Math.PI/2;p.push((cx+r*Math.cos(a)).toFixed(1)+' '+(cy+r*Math.sin(a)).toFixed(1))}return 'M'+p.join(' L')+' Z'},
 grad:function(id,stops,x2,y2){var s='<linearGradient id="'+id+'" x1="0" y1="0" x2="'+(x2||0)+'" y2="'+(y2===undefined?1:y2)+'">';for(var i=0;i<stops.length;i++)s+='<stop offset="'+stops[i][0]+'" stop-color="'+stops[i][1]+'"'+(stops[i][2]!==undefined?' stop-opacity="'+stops[i][2]+'"':'')+'/>';return s+'</linearGradient>'},
 rad:function(id,stops,cx,cy,r){var s='<radialGradient id="'+id+'" cx="'+(cx||.5)+'" cy="'+(cy||.5)+'" r="'+(r||.5)+'">';for(var i=0;i<stops.length;i++)s+='<stop offset="'+stops[i][0]+'" stop-color="'+stops[i][1]+'"'+(stops[i][2]!==undefined?' stop-opacity="'+stops[i][2]+'"':'')+'/>';return s+'</radialGradient>'},
 blur:function(id,sd){return '<filter id="'+id+'" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="'+sd+'"/></filter>'},
 t:function(x,y,size,str,fill,o){o=o||{};return '<text x="'+x+'" y="'+y+'" text-anchor="middle" font-family="'+(o.serif?"Noto Serif CJK JP,Noto Serif JP,serif":"Roboto,Arial,sans-serif")+'" font-weight="'+(o.fw||900)+'" font-size="'+size+'" fill="'+fill+'"'+(o.stroke?' stroke="'+o.stroke+'" stroke-width="'+(o.sw||3)+'" paint-order="stroke" stroke-linejoin="round"':'')+(o.style?' font-style="'+o.style+'"':'')+(o.extra||'')+'>'+str+'</text>'},
 ticks:function(cx,cy,r1,r2,n,col,w,op){var s='';for(var i=0;i<n;i++){var a=i*2*Math.PI/n;s+='<line x1="'+(cx+r1*Math.cos(a)).toFixed(1)+'" y1="'+(cy+r1*Math.sin(a)).toFixed(1)+'" x2="'+(cx+r2*Math.cos(a)).toFixed(1)+'" y2="'+(cy+r2*Math.sin(a)).toFixed(1)+'" stroke="'+col+'" stroke-width="'+w+'" stroke-linecap="round" opacity="'+(op||1)+'"/>'}return s},
 rough:function(cx,cy,r,n,j,seed){var p=[],x=seed||7;function R(){x=(x*16807)%2147483647;return x/2147483647}for(var i=0;i<n;i++){var a=i*2*Math.PI/n,rr=r+(R()-.5)*j;p.push((cx+rr*Math.cos(a)).toFixed(1)+' '+(cy+rr*Math.sin(a)).toFixed(1))}return 'M'+p.join(' L')+' Z'},
 crack:function(seed,cx,cy,len){var x=seed,p='M'+cx+' '+cy;function R(){x=(x*16807)%2147483647;return x/2147483647}var a=R()*6.28;for(var i=0;i<5;i++){a+=(R()-.5)*1.6;cx+=Math.cos(a)*len/5;cy+=Math.sin(a)*len/5;p+=' L'+cx.toFixed(1)+' '+cy.toFixed(1)}return p}
};
function makeIcons(T){
var U=0;function u(){return 'k'+(++U)}
var FONT='font-family="Roboto,Arial,Helvetica,sans-serif"';
function sv(vb,w,h,inner){return '<svg xmlns="http://www.w3.org/2000/svg" viewBox="'+vb+'" width="'+w+'" height="'+h+'" style="display:block;overflow:visible">'+inner+'</svg>'}
function sheen(g,op){return op?'<linearGradient id="'+g+'" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#fff" stop-opacity="'+op+'"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></linearGradient>':''}
function shape(kind,geo,pl,cx,cy){var s='',el=kind==='c'?'circle':'path';
 var at=kind==='c'?'cx="'+geo[0]+'" cy="'+geo[1]+'" r="'+geo[2]+'"':'d="'+geo+'"';
 if(pl.shadow)s+='<'+el+' '+at+' fill="rgba(0,0,0,.4)" transform="translate(0 4)"/>';
 if(pl.glow)s+='<'+el+' '+at+' fill="none" stroke="'+pl.glow+'" stroke-width="'+(pl.sw*2.6)+'" opacity=".75" filter="url(#'+pl.blur+')"/>';
 s+='<'+el+' '+at+' fill="'+pl.fill+'" stroke="'+pl.stroke+'" stroke-width="'+pl.sw+'" stroke-linejoin="round"/>';
 if(pl.dash){ if(kind==='c')s+='<circle cx="'+geo[0]+'" cy="'+geo[1]+'" r="'+(geo[2]-6)+'" fill="none" stroke="'+pl.dash+'" stroke-width="1.8" stroke-dasharray="5 4"/>';
  else s+='<path d="'+geo+'" fill="none" stroke="'+pl.dash+'" stroke-width="1.8" stroke-dasharray="5 4" transform="translate('+cx+' '+cy+') scale(.92) translate('+(-cx)+' '+(-cy)+')"/>'}
 return s}
function txt(x,y,size,str,pl,fill){return '<text x="'+x+'" y="'+y+'" text-anchor="middle" '+FONT+' font-weight="'+(pl.fw||800)+'" font-size="'+size+'" fill="'+(fill||pl.ink)+'"'+(pl.inkStroke?' stroke="'+pl.inkStroke+'" stroke-width="2.5" paint-order="stroke" stroke-linejoin="round"':'')+'>'+str+'</text>'}
var BUMP='M8 72 Q6 32 34 22 L136 14 Q154 14 154 32 L154 60 Q154 76 138 78 L26 82 Q9 83 8 72 Z';
var TRIG='M22 96 Q4 52 28 18 Q38 4 70 4 L142 4 Q156 4 156 18 L156 80 Q156 94 142 94 L40 98 Q26 99 22 96 Z';
var CROSS='M80 22 L120 22 L120 80 L178 80 L178 120 L120 120 L120 178 L80 178 L80 120 L22 120 L22 80 L80 80 Z';
if(T.BUMP)BUMP=T.BUMP;if(T.TRIG)TRIG=T.TRIG;if(T.CROSS)CROSS=T.CROSS;
function plate(kind){var g=u(),b=u(),pl=T.plate(g,kind||'body');pl.blur=b;pl.defs=(pl.defs||'')+'<filter id="'+b+'" x="-50%" y="-50%" width="200%" height="200%"><feGaussianBlur stdDeviation="3.2"/></filter>'+sheen(g+'s',pl.sheen);pl.sh=g+'s';return pl}
function gloss(pl,d,tr){return pl.sheen?'<path d="'+d+'" fill="url(#'+pl.sh+')" '+(tr||'')+'/>':''}
var out={COL:T.col,all:['A','B','X','Y','LB','RB','LT','RT','LS','RS','DPAD','BACK','GUIDE','START','L3','R3']};
out.knob=function(id,w,h){CUR=id;if(T.knob)return sv('0 0 100 100',w,h,T.knob(id,u));var pl=plate('inner'),r='';for(var k=14;k<=34;k+=6)r+='<circle cx="50" cy="50" r="'+k+'" fill="none" stroke="'+pl.ink+'" stroke-opacity=".18" stroke-width="1.6"/>';
 return sv('0 0 100 100',w,h,'<defs>'+pl.defs+'</defs>'+shape('c',[50,50,44],pl)+r+txt(50,59,22,id==='LS'?'L':'R',pl)+(pl.sheen?'<ellipse cx="50" cy="28" rx="27" ry="13" fill="url(#'+pl.sh+')"/>':''))};
out.svg=function(id,w,h){CUR=id;if((id==='LS'||id==='RS')&&T.stick)return sv('0 0 200 200',w,h,T.stick(id,u));if(id==='DPAD'&&T.dpad)return sv('0 0 200 200',w,h,T.dpad(u));if(T.small&&T.small[id])return sv('0 0 100 100',w,h,T.small[id](u));var pl=plate('body'),c;
 if(T.col[id]){return sv('0 0 100 100',w,h,T.face(id,T.col[id],u))}
 if(id==='LB'||id==='RB'){var m=id==='RB';return sv('0 0 160 84',w,h,'<defs>'+pl.defs+'</defs><g transform="'+(m?'translate(160 0) scale(-1 1)':'')+'">'+shape('p',BUMP,pl,80,50)+gloss(pl,'M16 62 Q16 34 38 28 L134 20 Q146 20 148 28 L146 34 L40 42 Q24 46 22 64 Z')+'</g>'+txt(80,58,30,(T.label&&T.label[id])||id,pl))}
 if(id==='LT'||id==='RT'){var m2=id==='RT',rg='';for(var i=0;i<4;i++)rg+='<path d="M'+(30+i*3)+' '+(26+i*14)+' L148 '+(22+i*14)+'" stroke="'+pl.ink+'" stroke-opacity=".28" stroke-width="2.4"/>';
  return sv('0 0 160 104',w,h,'<defs>'+pl.defs+'</defs><g transform="'+(m2?'translate(160 0) scale(-1 1)':'')+'">'+shape('p',TRIG,pl,90,50)+rg+gloss(pl,'M30 20 Q40 10 70 10 L142 10 Q150 10 150 18 L150 30 L44 34 Q30 34 30 20Z')+'</g>'+txt(92,72,30,(T.label&&T.label[id])||id,pl))}
 if(id==='LS'||id==='RS'){var t='';for(var k=0;k<16;k++)t+='<rect x="98" y="8" width="4" height="12" rx="2" fill="'+pl.ink+'" opacity=".45" transform="rotate('+(k*22.5)+' 100 100)"/>';
  return sv('0 0 200 200',w,h,'<defs>'+pl.defs+'</defs>'+shape('c',[100,100,94],pl)+'<circle cx="100" cy="100" r="80" fill="rgba(0,0,0,.5)"/>'+t+'<circle cx="100" cy="100" r="66" fill="none" stroke="'+pl.ink+'" stroke-opacity=".2" stroke-width="2"/>')}
 if(id==='DPAD'){var pi=plate('inner');return sv('0 0 200 200',w,h,'<defs>'+pl.defs+pi.defs+'</defs>'+shape('c',[100,100,94],pl)+shape('p',CROSS,pi,100,100)+gloss(pi,'M80 24 L120 24 L120 60 L80 60Z')+'<g fill="'+pi.ink+'" opacity=".85"><path d="M100 36 L112 58 L88 58Z"/><path d="M100 164 L112 142 L88 142Z"/><path d="M36 100 L58 88 L58 112Z"/><path d="M164 100 L142 88 L142 112Z"/></g><circle cx="100" cy="100" r="12" fill="rgba(0,0,0,.45)" stroke="'+pi.ink+'" stroke-opacity=".3" stroke-width="2"/>')}
 var G={BACK:'<path d="M28 50 L48 32 L48 43 L72 43 L72 57 L48 57 L48 68 Z" fill="'+pl.ink+'"/>',START:'<path d="M38 34 L68 50 L38 66 Z" fill="'+pl.ink+'"/>',
  GUIDE:'<circle cx="50" cy="50" r="28" fill="none" stroke="'+(T.guide||pl.ink)+'" stroke-width="5" stroke-dasharray="38 8" transform="rotate(-70 50 50)"/><path d="M39 39 L61 61 M61 39 L39 61" stroke="'+pl.ink+'" stroke-width="7" stroke-linecap="round"/>',
  L3:txt(50,62,32,'L3',pl),R3:txt(50,62,32,'R3',pl)};
 if(G[id])return sv('0 0 100 100',w,h,'<defs>'+pl.defs+'</defs>'+shape('c',[50,50,45],pl)+G[id]+(pl.sheen?'<ellipse cx="50" cy="29" rx="28" ry="13" fill="url(#'+pl.sh+')"/>':''));
 return ''};
return out}


var AB={A:['#ffe27a','#ffa51e','#7a3a00'],B:['#ff7a70','#d3141b','#6e080c'],X:['#ffb08a','#ff5a1e','#7a1f00'],Y:['#fff6d6','#ffe08a','#8a6a00']};
function aface(id,u){var c=AB[id],g=u(),f=u();return '<defs>'+H.grad(g,[[0,c[0]],[.5,c[1]],[1,c[2]]])+H.blur(f,2.5)+'</defs><circle cx="50" cy="56" r="45" fill="rgba(0,0,0,.5)"/><circle cx="50" cy="50" r="46" fill="#120808" stroke="#ffb300" stroke-width="3"/><circle cx="50" cy="50" r="38" fill="url(#'+g+')" stroke="#120808" stroke-width="2.5"/><ellipse cx="50" cy="31" rx="26" ry="11" fill="#fff" opacity=".28"/>'+H.t(50,64,44,id,'#fff',{fw:900,style:'italic',stroke:c[2],sw:6})}
function abtn(inner,u,ring){var g=u();return '<defs>'+H.grad(g,[[0,'#fff0c0'],[.5,'#ffb300'],[.55,'#e07a10'],[1,'#ffd23a']])+'</defs><circle cx="50" cy="55" r="45" fill="rgba(0,0,0,.5)"/><circle cx="50" cy="50" r="45" fill="url(#'+g+')" stroke="'+(ring||'#7a1008')+'" stroke-width="4"/><ellipse cx="50" cy="27" rx="28" ry="11" fill="#fff" opacity=".35"/>'+inner}
var TA={col:{A:1,B:1,X:1,Y:1},
 BUMP:'M22 14 H138 A18 18 0 0 1 156 32 V52 A18 18 0 0 1 138 70 H22 A18 18 0 0 1 4 52 V32 A18 18 0 0 1 22 14Z',
 TRIG:'M26 6 H134 A22 22 0 0 1 156 28 V74 A22 22 0 0 1 134 96 H26 A22 22 0 0 1 4 74 V28 A22 22 0 0 1 26 6Z',
 label:{LB:'LB',RB:'RB',LT:'LT',RT:'RT'},
 plate:function(g,k){return {defs:H.grad(g,[[0,'#ffd23a'],[.5,'#ff8a1e'],[1,'#c4141b']]),fill:'url(#'+g+')',stroke:'#2a0806',sw:4,ink:'#fff',inkStroke:'#2a0806',sheen:.3,shadow:1,fw:900}},
 face:function(id,col,u){return aface(id,u)},
 stick:function(id,u){var g=u(),f=u(),L=id==='LS';return '<defs>'+H.rad(g,[[0,'#ffe08a'],[.6,'#ff8a1e'],[1,'#7a1008']],.4,.3,.85)+H.blur(f,6)+'</defs><circle cx="100" cy="100" r="92" fill="#ffb300" opacity=".35" filter="url(#'+f+')"/><circle cx="100" cy="100" r="94" fill="#120808" fill-opacity=".72" stroke="#ffb300" stroke-width="5"/><circle cx="100" cy="100" r="76" fill="none" stroke="#ff8a1e" stroke-width="3" stroke-dasharray="10 8"/><circle cx="100" cy="106" r="58" fill="rgba(0,0,0,.55)"/><circle cx="100" cy="100" r="58" fill="url(#'+g+')" stroke="#120808" stroke-width="4"/><ellipse cx="100" cy="72" rx="34" ry="14" fill="#fff" opacity=".28"/>'+H.t(100,116,46,L?'L':'R','#fff',{fw:900,style:'italic',stroke:'#2a0806',sw:6})},
 dpad:function(u){var g=u();return '<defs>'+H.grad(g,[[0,'#ffd23a'],[.55,'#ff8a1e'],[1,'#c4141b']])+'</defs><circle cx="100" cy="100" r="94" fill="#120808" fill-opacity=".72" stroke="#ffb300" stroke-width="5"/><path d="M78 24 H122 V78 H176 V122 H122 V176 H78 V122 H24 V78 H78Z" fill="rgba(0,0,0,.55)" transform="translate(0 7)"/><path d="M78 20 H122 V78 H180 V122 H122 V180 H78 V122 H20 V78 H78Z" fill="url(#'+g+')" stroke="#2a0806" stroke-width="4" stroke-linejoin="round"/><path d="M80 24 H120" stroke="#fff" stroke-opacity=".4" stroke-width="3"/><g fill="#ffb300" stroke="#2a0806" stroke-width="2"><path d="M100 32 L114 56 H86Z"/><path d="M100 168 L114 144 H86Z"/><path d="M32 100 L56 86 V114Z"/><path d="M168 100 L144 86 V114Z"/></g><circle cx="100" cy="100" r="14" fill="#120808" stroke="#ffb300" stroke-width="3"/>'},
 small:{
  BACK:function(u){return abtn('<path d="M26 50 L50 30 L50 43 L74 43 L74 57 L50 57 L50 70Z" fill="#2a0806"/>',u)},
  START:function(u){return abtn('<path d="M36 28 L72 50 L36 72Z" fill="#2a0806"/>',u)},
  GUIDE:function(u){return abtn('<path d="M50 24 L76 46 V74 H58 V56 H42 V74 H24 V46Z" fill="none" stroke="#2a0806" stroke-width="7" stroke-linejoin="round"/>',u)},
  L3:function(u){return abtn(H.t(50,62,30,'L3','#2a0806',{fw:900,style:'italic'}),u)},
  R3:function(u){return abtn(H.t(50,62,30,'R3','#2a0806',{fw:900,style:'italic'}),u)}}};
window.ICONS=makeIcons(TA);
