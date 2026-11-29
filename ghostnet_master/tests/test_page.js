'use strict';
const assert=require('node:assert/strict');
const fs=require('node:fs');
const vm=require('node:vm');
class Element {
  constructor(tag){this.tagName=tag;this.children=[];this.textContent='';this.hidden=false;this.disabled=false;this.events={};this.attributes={};this.classes=new Set();this.classList={add:name=>this.classes.add(name),remove:name=>this.classes.delete(name),toggle:(name,force)=>{const on=force===undefined?!this.classes.has(name):force;if(on)this.classes.add(name);else this.classes.delete(name);return on;}};}
  append(node){this.children.push(node);}
  replaceChildren(...nodes){this.children=nodes;}
  addEventListener(event,listener){this.events[event]=listener;}
  setAttribute(name,value){this.attributes[name]=value;}
}
const nodes={};
const document={getElementById:id=>nodes[id]||(nodes[id]=new Element('div')),createElement:tag=>new Element(tag),querySelectorAll:()=>[]};
const fixtures={ap:fs.readFileSync('validation/stub-SCANAP.txt','utf8'),sta:fs.readFileSync('validation/stub-SCANSTA.txt','utf8')};
const calls=[];
const fetch=async(path,options={})=>{
  calls.push([path,options]);
  if(path==='/api/status')return {ok:true,json:async()=>({stub_mode:true})};
  return {ok:true,text:async()=>path==='/api/stop'?'DONE\n':fixtures[path.split('/').at(-1)]};
};
const html=fs.readFileSync('main/index.html','utf8');
const script=html.match(/<script>([\s\S]*)<\/script>/)[1];
const context={document,fetch,window:{},AbortController,console,setTimeout,clearTimeout};
vm.runInNewContext(script,context,{filename:'embedded-index.html'});
const app=context.window.GhostNet;
(async()=>{
  await nodes['scan-ap'].events.click();
  const rows=nodes['table-body'].children;
  assert.equal(rows.length,4);
  assert.equal(rows[0].children[1].textContent,'Workshop WiFi');
  assert.equal(rows[2].children[1].textContent,'(hidden)');
  assert.equal(nodes.status.textContent,'Scan complete. 4 results.');
  assert.equal(calls.at(-1)[0],'/api/scan/ap');
  assert.equal(calls.at(-1)[1].method,'POST');
  const edge='AP 0 02:11:22:33:44:50 -50 6   leading  and trailing \nDONE\n';
  assert.equal(app.parseResponse(edge,'ap')[0].ssid,'  leading  and trailing ');
  for(const text of ['DONE','AP 0 02:11:22:33:44:50 -40 6 test\n','DONE\nDONE\n','ERR SCANAP\nDONE\n'])assert.throws(()=>app.parseResponse(text,'ap'));
  const malicious='<img src=x onerror=alert(1)>';
  app.renderResult('ap',app.parseResponse('AP 0 02:11:22:33:44:50 -40 6 '+malicious+'\nDONE\n','ap'));
  assert.equal(nodes['table-body'].children[0].children[1].textContent,malicious);
  assert.equal(nodes['table-body'].children[0].children[1].children.length,0);
  await nodes['scan-sta'].events.click();
  assert.equal(nodes['table-body'].children.length,3);
  assert.equal(nodes['table-body'].children[0].children[0].textContent,'02:AA:BB:CC:DD:01');
  assert.equal(nodes['table-body'].children[2].children[1].textContent,'02:11:22:33:44:60');
  assert.equal(nodes['results-title'].textContent,'Stations');
  assert.equal(nodes.status.textContent,'Scan complete. 3 results.');
  assert.throws(()=>app.parseResponse('STA invalid invalid\nDONE\n','sta'));
  await nodes.stop.events.click();
  assert.equal(nodes.status.textContent,'Stopped.');
  assert.equal(calls.at(-1)[0],'/api/stop');
  console.log('AP and STA button → stub response → parsed table passed; SSID edge cases, text rendering and Stop passed');
})().catch(error=>{console.error(error);process.exitCode=1;});
