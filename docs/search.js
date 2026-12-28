(function(){var q=document.getElementById('q'),r=document.getElementById('res');if(!q||typeof WST_INDEX==='undefined')return;
function run(){var t=q.value.trim().toLowerCase();if(!t){r.style.display='none';return}var w=t.split(/\s+/),hits=[];
WST_INDEX.forEach(function(p){var title=p.t.toLowerCase(),sum=p.s.toLowerCase(),sc=0;
for(var i=0;i<w.length;i++){if(title===w[i])sc+=10;else if(title.indexOf(w[i])===0)sc+=6;else if(title.indexOf(w[i])>-1)sc+=4;else if(sum.indexOf(w[i])>-1)sc+=1;else{sc=0;break}}
if(sc>0)hits.push([sc,p])});hits.sort(function(a,b){return b[0]-a[0]||a[1].t.localeCompare(b[1].t)});
r.innerHTML=hits.slice(0,14).map(function(h){var p=h[1];return '<li><a href="'+p.u+'">'+p.t.replace(/</g,'&lt;')+' <small>'+p.g+'</small></a></li>'}).join('')||'<li><a>No results</a></li>';r.style.display='block'}
q.addEventListener('input',run);document.addEventListener('click',function(e){if(!r.contains(e.target)&&e.target!==q)r.style.display='none'})})();
