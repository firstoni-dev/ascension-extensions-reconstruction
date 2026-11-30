from pathlib import Path
import json, subprocess, tempfile
root=Path(__file__).resolve().parents[1]
cases=json.loads((root/'tests/database_url_cases.json').read_text())
D='https://coa-core.cc/'
# configured site value -> site used (anything unusable falls back to the default)
base_cases=[(D,D),('https://coa-core.cc',D),('http://db.example.org/wow',"http://db.example.org/wow/"),
    ('https://db.example.org/',"https://db.example.org/"),('',D),('https://',D),('http://',D),
    ('file:///C:/Windows/system32/calc.exe',D),('ms-settings:',D),('javascript:alert(1)',D),
    ('ftp://db.example.org/',D),('https://db.example.org/ x',D),('https://db.example.org/"',D),
    ('https://db.example.org/\x7f',D),('HTTPS://db.example.org/',D),('https://db.example.org/a|b',D)]
custom=[('?npc=448','https://db.example.org/npcs/448'),('?items','https://db.example.org/database/items'),
    ('?weakaura=1','https://db.example.org/database'),('?npc=0',None)]
def run(exe,args,lines):
    return subprocess.run([str(exe)]+args,input='\n'.join(lines)+'\n',text=True,capture_output=True,check=True).stdout.splitlines()
with tempfile.TemporaryDirectory() as folder:
    exe=Path(folder)/'database-url-test'
    subprocess.run(['g++','-std=c++11','-Wall','-Wextra','-Werror','-pedantic','-I'+str(root/'src'),str(root/'tests/database_url.cpp'),'-o',str(exe)],check=True)
    assert run(exe,[],[q for q,e in cases])==[e if e is not None else '<invalid>' for q,e in cases]
    assert run(exe,['base'],[v for v,e in base_cases])==[e for v,e in base_cases]
    assert run(exe,['https://db.example.org'],[q for q,e in custom])==[e if e is not None else '<invalid>' for q,e in custom]
print('PASS',len(cases)+len(base_cases)+len(custom),'database URL cases')
