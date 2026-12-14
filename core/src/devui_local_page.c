/* The login page of the local mode (devui_local.h; F3 T9.1, P77): served by the board at /_devui/login and as the
 * answer to a page asked for without login. An http:// page of a private IP is no secure context: no crypto.subtle,
 * so the SHA-256 and the HMAC are its own (the constants from the primes, as FIPS 180-4 defines them). It sends the
 * answer to the board's challenge, never the password (spec §13g). pt-BR, or English by the browser's language. */

#include "devui/devui_local.h"

const char devui_local_login_html[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\">"
    "<title>ThingFace</title><style>body{font:16px system-ui,sans-serif;max-width:22em;margin:3em auto;padding:0 1em;"
    "color-scheme:light dark}input,button{font:inherit;width:100%;box-sizing:border-box;padding:.5em;margin:.4em 0}"
    "#m{min-height:1.5em}</style></head><body><h1 id=\"t\">Entrar na placa</h1>"
    "<form id=\"f\"><label for=\"s\" id=\"l\">Senha local</label>"
    "<input id=\"s\" autocomplete=\"current-password\" autocapitalize=\"characters\" spellcheck=\"false\" "
    "placeholder=\"XXXX-XXXX-XXXX-XXXX\" required><button id=\"b\">Entrar</button></form><p id=\"m\" role=\"status\">"
    "</p><script>\n"
    "const en=!/^pt/i.test(navigator.language||''),T=en?['Sign in to the board','Local password','Sign in',"
    "'Wrong password','Too many tries: wait ','s','Could not reach the board']:['Entrar na placa','Senha local',"
    "'Entrar','Senha errada','Muitas tentativas: espere ','s','A placa n\\u00e3o respondeu'];\n"
    "['t','l','b'].forEach((k,i)=>document.getElementById(k).textContent=T[i]);\n"
    "const P=[];for(let n=2;P.length<64;n++)if(P.every(p=>n%p))P.push(n);\n"
    "const fr=(x,e)=>(x**e%1*4294967296)>>>0,K=P.map(p=>fr(p,1/3)),H0=P.slice(0,8).map(p=>fr(p,.5));\n"
    "const r=(x,n)=>x>>>n|x<<32-n;\n"
    "function sha(b){const l=b.length,n=l+72>>6<<6,m=new Uint8Array(n),d=new DataView(m.buffer),w=new Uint32Array(64),"
    "h=H0.slice();m.set(b);m[l]=128;d.setUint32(n-4,l*8);for(let o=0;o<n;o+=64){for(let i=0;i<64;i++)w[i]=i<16?"
    "d.getUint32(o+4*i):(r(w[i-15],7)^r(w[i-15],18)^w[i-15]>>>3)+w[i-7]+(r(w[i-2],17)^r(w[i-2],19)^w[i-2]>>>10)+w[i-16]"
    ";let[a,b2,c,e,f,g,k,j]=[h[0],h[1],h[2],h[4],h[5],h[6],h[7],h[3]];for(let i=0;i<64;i++){const t1=k+(r(e,6)^r(e,11)"
    "^r(e,25))+(e&f^~e&g)+K[i]+w[i]|0,t2=(r(a,2)^r(a,13)^r(a,22))+(a&b2^a&c^b2&c)|0;k=g;g=f;f=e;e=j+t1|0;j=c;c=b2;b2=a;"
    "a=t1+t2|0}[a,b2,c,j,e,f,g,k].forEach((v,i)=>h[i]=h[i]+v|0)}const o=new Uint8Array(32),q=new DataView(o.buffer);"
    "h.forEach((v,i)=>q.setUint32(4*i,v));return o}\n"
    "const cat=(...a)=>{const o=new Uint8Array(a.reduce((s,x)=>s+x.length,0));let i=0;for(const x of a){o.set(x,i);"
    "i+=x.length}return o};\n"
    "function hmac(key,msg){const k=new Uint8Array(64);k.set(key);return sha(cat(k.map(x=>x^92),sha(cat(k.map(x=>x^54)"
    ",msg))))}\n"
    "const hx=b=>Array.from(b,x=>x.toString(16).padStart(2,'0')).join(''),un=s=>new Uint8Array(s.match(/../g).map(x=>"
    "parseInt(x,16)));\n"
    "const say=t=>document.getElementById('m').textContent=t;\n"
    "document.getElementById('f').onsubmit=async ev=>{ev.preventDefault();try{\n"
    "const s=document.getElementById('s').value.toUpperCase().replace(/[^0-9A-Z]/g,'').replace(/O/g,'0')"
    ".replace(/[IL]/g,'1'),nr=await fetch('/_devui/nonce',{cache:'no-store'}),nj=await nr.json();\n"
    "if(!nr.ok){say(T[4]+Math.ceil((nj.retry_after_ms||0)/1e3)+T[5]);return}\n"
    "const c=crypto.getRandomValues(new Uint8Array(16)),p=hmac(new TextEncoder().encode(s),cat(new TextEncoder()"
    ".encode('devui.1/local\\0'),un(nj.n),c));\n"
    "const lr=await fetch('/_devui/login',{method:'POST',headers:{'content-type':'application/x-www-form-urlencoded'},"
    "body:'n='+nj.n+'&c='+hx(c)+'&p='+hx(p),cache:'no-store'});\n"
    "if(lr.ok){if(location.pathname.startsWith('/_devui/'))location.replace('/');else location.reload();return}\n"
    "const lj=await lr.json().catch(()=>({}));say(lr.status===429?T[4]+Math.ceil((lj.retry_after_ms||0)/1e3)+T[5]:"
    "T[3])}catch(e){say(T[6])}};\n"
    "</script></body></html>\n";

const size_t devui_local_login_html_len = sizeof devui_local_login_html - 1u;
