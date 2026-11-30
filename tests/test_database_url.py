from pathlib import Path
import json, subprocess, tempfile
root=Path(__file__).resolve().parents[1]
cases=json.loads((root/'tests/database_url_cases.json').read_text())
with tempfile.TemporaryDirectory() as folder:
    exe=Path(folder)/'database-url-test'
    subprocess.run(['g++','-std=c++11','-Wall','-Wextra','-Werror','-pedantic','-I'+str(root/'src'),str(root/'tests/database_url.cpp'),'-o',str(exe)],check=True)
    output=subprocess.run([str(exe)],input='\n'.join(q for q,e in cases)+'\n',text=True,capture_output=True,check=True).stdout.splitlines()
    assert output==[e if e is not None else '<invalid>' for q,e in cases]
print('PASS',len(cases),'database URL cases')
