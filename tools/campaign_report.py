"""Offline viewer for campaign_matrix CSVs."""
import csv
import json
from pathlib import Path
import sys


def render(path):
    with path.open(encoding='utf-8-sig') as f:
        rows = list(csv.DictReader(f))
    payload = json.dumps(rows, ensure_ascii=False).replace('<', r'\u003c')
    page = """<!doctype html><html lang="zh"><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>全军出击 · 关卡分析</title><style>
body{background:#101821;color:#eef4fa;margin:4vw;font:15px system-ui;font-variant-numeric:tabular-nums}
h1{font-size:28px;margin:6px 0}small{letter-spacing:2px;color:#74d5c7}p{color:#b9c8d8;line-height:1.7}
select,input{background:#203246;color:white;border:1px solid #435467;padding:9px;margin:0 8px 8px 0;border-radius:6px}
div{overflow:auto;max-height:67vh}table{border-collapse:collapse;white-space:nowrap;width:100%}th,td{padding:10px;border-bottom:1px solid #304157;text-align:right}
th{position:sticky;top:0;background:#243648}tr:hover{background:#243648}td:first-child{text-align:left}
.harder,.easier{color:#ffb975}.timeout{color:#e4a6cb}.in_band{color:#60dcbd}strong{color:#6be7cc}
</style><small>EDF6 / ALL FORCES</small><h1>重制战役 · 关卡分析</h1>
<p>目标由关卡定位、游戏难度和玩家水平决定。待定表示样本区间跨过目标边界。胜率色条只表示样本值。筛查区间较宽时保留待定，超过 900 秒继续模拟至分出胜负或达到 3600 秒。未决场次保留在平局中。</p>
<section id="filters"><input id="query" placeholder="搜索任务编号"></section><p id="summary"></p>
<div><table><thead><tr><th>任务包 · 顺序 / 脚本</th><th>定位</th><th>模式</th><th>难度</th><th>水平</th><th>局数</th><th>胜率</th><th>目标</th><th>超过 900 秒</th><th>未决</th><th>平局</th><th>用时</th><th>玩家伤害占比</th><th>末批阵亡热点 X/Z</th><th>判断</th></tr></thead><tbody id="body"></tbody></table></div>
<p>鼠标悬停胜率查看 Wilson 区间。纯 NPC 仅作诊断。地图碰撞、事件与职业装备为近似模拟，样本少时请勿据此直接改兵力。</p>
<script>
const rows=DATA, names={relief:'轻松',standard:'常规',hard:'困难',peak:'攻坚',npc:'纯 NPC',solo:'离线单人',regular:'普通',novice:'新手',expert:'高手',veteran:'熟练',timeout:'超时偏多',uncertain:'待定',diagnostic:'仅诊断',in_band:'符合',harder:'偏难',easier:'偏易',no_allies:'无友军',not_sampled:'未抽样'};
const text=x=>names[x]||(/^net/.test(x)?'联机 '+x.slice(3)+' 人':x);
const pct=x=>x==null||x===''?'—':Math.round(100*x)+'%';
const span=x=>x?x.slice(1,-1).split(',').map(pct).join('–'):'—';
const list=[], q=document.querySelector('#query');
for(const [k,title] of Object.entries({pack:'任务包',intent:'定位',mode:'人数',difficulty:'难度',skill:'水平',status:'判断'})){
 let s=document.createElement('select');s.add(new Option('全部'+title,''));
 for(let x of [...new Set(rows.map(r=>r[k]))].sort())s.add(new Option(k==='pack'?['本篇','DLC1','DLC2'][x]:text(x),x));
 document.querySelector('#filters').append(s);s.onchange=draw;list.push([k,s]);
}
function draw(){
 const filtered=rows.filter(r=>list.every(([k,s])=>!s.value||r[k]===s.value)&&r.mission.toLowerCase().includes(q.value.toLowerCase()));
 document.querySelector('#summary').textContent=new Set(filtered.map(r=>r.mission)).size+' 关 · '+filtered.length+' 个组合 · '+filtered.reduce((a,r)=>a+Number(r.runs),0)+' 局 · 样本胜率在目标内 '+filtered.filter(r=>r.mode!=='npc'&&r.runs!=='0'&&r.target.slice(1,-1).split(',').every((n,i)=>i?+r.rework_friend<=+n:+r.rework_friend>=+n)).length+' 组';
 const body=document.querySelector('#body');body.replaceChildren();
 for(const r of filtered){
 let tr=body.insertRow(), w=r.rework_friend;
 for(const x of [['本篇','DLC1','DLC2'][r.pack]+' '+r.number+' / '+r.mission.split('/')[1],text(r.intent),text(r.mode),r.difficulty.toUpperCase(),text(r.skill),r.runs,pct(w),r.mode==='npc'?'—':span(r.target),pct(r.rework_over_window),pct(r.rework_unresolved),pct(r.rework_draw),r.rework_duration?Math.round(r.rework_duration)+' s':'—',pct(r.rework_player_damage_share),r.rework_peak?['x','z'].map(k=>Math.round(JSON.parse(r.rework_peak.replaceAll("'",'"'))[k])).join(' / '):'—',text(r.status)])tr.insertCell().textContent=x;
 tr.lastChild.className=r.status;
 if(w){tr.cells[6].style.background='linear-gradient(90deg,#226561 '+pct(w)+',transparent 0)';tr.cells[6].title=span(r.rework_ci)}
 }}
q.oninput=draw;draw();
</script></html>"""
    path.with_suffix('.html').write_text(page.replace('rows=DATA','rows='+payload),encoding='utf8')


if __name__=='__main__':
    for name in sys.argv[1:]:
        render(Path(name))
