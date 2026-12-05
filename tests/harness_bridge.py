"""Isolated Harness CLI bridge and binary transfer integration checks; no real model calls."""
import json,os,subprocess,sys,tempfile,time,socket,urllib.request,urllib.error
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def main():
 with tempfile.TemporaryDirectory(prefix='local-agent-harness-') as temp:
  work=Path(temp); workspace=work/'workspace 中文';workspace.mkdir()
  fixture=work/'fake harness.py'
  fixture.write_text('''import json,sys,re,pathlib
args=sys.argv[1:]
if '--help' in args: print('HARNESS_HELP');sys.exit()
if '--dump-config' in args:
 print('- id: agent-default-model\\n  name: adapter\\n  config:\\n    provider: kobold\\n    model: local\\n- id: next\\n  name: other');sys.exit()
prompt=sys.stdin.read()
if 'FAIL_TASK' in prompt: print(json.dumps({'type':'error','message':'fixture failure'}));sys.exit(3)
if 'TIMEOUT_TASK' in prompt: __import__('time').sleep(5)
pathlib.Path('captured.json').write_text(json.dumps({'args':args,'prompt':prompt}),encoding='utf8')
if '--patch' in args:
 patch=pathlib.Path(args[args.index('--patch')+1]); pathlib.Path('patch.txt').write_text(patch.read_text())
output=re.search(r'Write deliverable files to: (.+)',prompt).group(1)
pathlib.Path(output,'result.bin').write_bytes(bytes(range(256)))
for event in [{'type':'session','sessionId':'session-stub'},{'type':'thinking','text':'plan'},{'type':'tool_call','callId':'c1','tool':'shell','input':{'command':'echo ok'}},{'type':'tool_result','callId':'c1','status':'completed','result':'ok'},{'type':'status','phase':'step_end','usage':{'prompt_tokens':3}},{'type':'final','sessionId':'session-stub','reason':{'kind':'completed'},'text':'done'}]: print(json.dumps(event),flush=True)
''',encoding='utf8')
  launcher=work/'fake harness.cmd';launcher.write_text('@echo off\r\n"'+sys.executable+'" "'+str(fixture)+'" %*\r\n',encoding='utf8')
  with socket.socket() as sock:sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
  cfg={'workspace':str(workspace),'server':{'host':'127.0.0.1','port':port,'api_key':'test-key'},'kobold':{'auto_start':False},'harness':{'path':str(launcher),'profile':'headless','reasoning_effort':'high','prompt_prefix':'PREFIX','prompt_suffix':'SUFFIX'},'caller_instructions':'CALLER ONLY'}
  config=work/'config.json';config.write_text(json.dumps(cfg),encoding='utf8')
  base=[str(ROOT/'dsh-agent.exe'),'--config',str(config)]
  source=workspace/'input.txt';source.write_text('hello')
  task='中文 "quoted" & echo SHOULD_NOT_EXECUTE\n'+('long '*15000)
  result=subprocess.run(base+['ask','--detail','json','--files-json',json.dumps([str(source)]),'--system','CALLER SYSTEM'],input=task,encoding='utf8',capture_output=True,timeout=20)
  assert result.returncode==0,result.stderr+result.stdout
  j=json.loads(result.stdout);assert j['final']=='done' and j['thinking']=='plan' and j['session']=='session-stub'
  assert j['files'][0]['size']==256
  cap=json.loads((workspace/'captured.json').read_text()); assert task in cap['prompt'] and 'PREFIX' in cap['prompt'] and 'SUFFIX' in cap['prompt'] and 'CALLER SYSTEM' in cap['prompt'] and 'CALLER ONLY' not in cap['prompt']
  patch=(workspace/'patch.txt').read_text();assert 'provider: kobold' in patch and 'model: local' in patch and 'reasoningEffort: "high"' in patch and 'next' not in patch
  assert not list(workspace.rglob('.effort.yml'))
  result=subprocess.run(base+['harness','--','--help'],encoding='utf8',capture_output=True,timeout=10)
  assert result.returncode==0 and 'HARNESS_HELP' in result.stdout
  failed=subprocess.run(base+['ask','--detail','json','FAIL_TASK'],encoding='utf8',capture_output=True,timeout=10)
  assert failed.returncode==1 and 'Harness exited 3' in json.loads(failed.stdout)['error']
  server=subprocess.Popen(base+['serve'],stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
  url=f'http://127.0.0.1:{port}'
  def req(path,method='GET',data=None,key='test-key'):
   r=urllib.request.Request(url+path,data=data,method=method,headers={'Authorization':'Bearer '+key,'Content-Type':'application/octet-stream'})
   return urllib.request.urlopen(r,timeout=15)
  try:
   for _ in range(100):
    try:req('/health');break
    except OSError:time.sleep(.05)
   raw=bytes(range(256))*20
   uploaded=json.load(req('/api/files?name=test.bin','PUT',raw))
   assert req(uploaded['download_url']).read()==raw
   try:req(uploaded['download_url'],key='wrong');raise AssertionError('auth bypass')
   except urllib.error.HTTPError as e:assert e.code==401
   try:req('/api/files?path=../outside');raise AssertionError('traversal')
   except urllib.error.HTTPError as e:assert e.code==400
   body={'messages':[{'role':'user','content':'hello'}],'files':[uploaded['path']],'reasoning_effort':'inherit'}
   answer=json.load(req('/v1/chat/completions','POST',json.dumps(body).encode()))
   assert answer['choices'][0]['message']['content']=='done' and answer['agent']['files']
   cap=json.loads((workspace/'captured.json').read_text());assert '--patch' not in cap['args'] and uploaded['path'] in cap['prompt']
   body['stream']=True
   sse=req('/v1/chat/completions','POST',json.dumps(body).encode()).read().decode()
   assert 'agent-files' in sse and 'data: [DONE]' in sse and 'done' in sse
   assert json.load(req('/api/instructions'))['instructions']=='CALLER ONLY'
   subprocess.run(base+['files','get',uploaded['path'],str(work/'download.bin'),'--url',url],check=True,capture_output=True)
   assert (work/'download.bin').read_bytes()==raw
  finally:
   server.terminate();server.wait(timeout=5)
  cfg['upstream']={'request_timeout_ms':100};cfg['harness']['reasoning_effort']='inherit';config.write_text(json.dumps(cfg))
  timed=subprocess.run(base+['ask','--detail','json','TIMEOUT_TASK'],encoding='utf8',capture_output=True,timeout=10)
  assert timed.returncode==1 and 'timed out' in json.loads(timed.stdout)['error']
 print('PASS: CLI/stdin, Unicode/long prompts, effort patch, output levels, input/output files, HTTP/auth/traversal, binary download')
if __name__=='__main__':main()

