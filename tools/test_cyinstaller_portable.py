"""Exercise actual managed portable copies, update, rollback and data isolation.
Linux --ui-route drives only the application's internal MCP UI and its updater
inside Xvfb. Windows uses the real engine close/relaunch protocol.
"""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import time
import zipfile

sys.path.insert(0,str(Path(__file__).parent/'mcp'))
from test_shaderixel_mcp import Mcp,wait_for
APP='mrmybal.shaderixel'
SUFFIX='.exe' if os.name=='nt' else ''
PLATFORM='win-x64' if os.name=='nt' else 'linux-x64'

def unpack(archive,target):
    with zipfile.ZipFile(archive) as z:
        for row in z.infolist():
            path=(target/row.filename).resolve()
            assert path.is_relative_to(target.resolve())
            z.extract(row,target)
            if os.name!='nt' and not row.is_dir():
                mode=row.external_attr>>16
                if mode:path.chmod(mode&0o777)

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def close(pid):
    if os.name!='nt':
        os.kill(pid,signal.SIGTERM)
        return
    from ctypes import wintypes
    user32=ctypes.WinDLL('user32')
    callback=ctypes.WINFUNCTYPE(wintypes.BOOL,wintypes.HWND,wintypes.LPARAM)
    @callback
    def visit(hwnd,_):
        process_id=wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd,ctypes.byref(process_id))
        if process_id.value==pid:user32.PostMessageW(hwnd,0x0010,0,0)
        return True
    user32.EnumWindows(visit,0)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--release',required=True,type=Path)
    parser.add_argument('--baseline-release',required=True,type=Path)
    parser.add_argument('--work-dir',required=True,type=Path)
    parser.add_argument('--ui-route',action='store_true')
    args=parser.parse_args()
    root=args.work_dir.resolve()
    if root.exists():parser.error('Choose a fresh isolated work directory')
    root.mkdir(parents=True)
    checks=[]
    processes=[]
    def check(name,condition=True):
        assert condition,name
        checks.append(name);print('PASS: '+name,flush=True)
        (root/'results.json').write_text(json.dumps(checks,indent=2)+'\n')
    home=root/'home';home.mkdir()
    env=dict(os.environ,HOME=str(home),XDG_CONFIG_HOME=str(home/'.config'),
             XDG_DATA_HOME=str(home/'.local/share'),XDG_CACHE_HOME=str(home/'.cache'),
             XDG_STATE_HOME=str(home/'.local/state'),CYI_SANDBOX=str(root/'sandbox'),
             CYI_RELEASES_DIR=str(root/'releases'))
    env.pop('SHADERIXEL_MCP_STATE_DIR',None)
    current=json.loads((args.release/'update.json').read_text())['version']
    old=json.loads((args.baseline_release/'update.json').read_text())['version']
    assert current!=old
    release=root/'releases/MrMybal/Shaderixel'/('v'+current);release.mkdir(parents=True)
    # Copy only the actual update inputs; a corrupted normal payload is a decoy
    # proving that portable operations select portable_payload.
    for name in ['update.json','cyinstaller.json',f'cyinstall-{PLATFORM}.zip',
                 f'Shaderixel-{current}-{PLATFORM}-portable-payload.zip']:
        shutil.copy2(args.release/name,release/name)
    (release/f'Shaderixel-{current}-{PLATFORM}.zip').write_bytes(b'not a portable payload')
    a=root/'portable A';b=root/'portable B'
    for folder in (a,b):
        unpack(args.baseline_release/f'Shaderixel-{old}-{PLATFORM}-portable.zip',folder)
        config=folder/'UserData/config';config.mkdir(parents=True,exist_ok=True)
        (config/'shaderixel_settings.json').write_text(json.dumps({
            'ai':{'mcpProfile':'free','autoStart':True},'updates':{'checkAtStartup':False,'includePrereleases':True},
            'ui':{'language':'en'}}))
        (folder/'UserData/data/Templates').mkdir(parents=True)
        (folder/'UserData/data/Templates/personal.sxl').write_bytes(b'user library '+folder.name.encode())
        (folder/'exports').mkdir()
    a.rename(root/'moved portable A');a=root/'moved portable A'
    check('two complete managed portable copies extracted; first copy moved before use')
    def run(folder,*arguments,expected=(0,),timeout=900):
        result=subprocess.run([str(folder/'_cyinstall'/('cyinstall'+SUFFIX)),'--json',*map(str,arguments)],
                              cwd=home,env=env,capture_output=True,text=True,timeout=timeout)
        with (root/'engine-commands.jsonl').open('a') as log:
            log.write(json.dumps({'folder':str(folder),'argv':list(map(str,arguments)),
                                 'code':result.returncode,'stdout':result.stdout,'stderr':result.stderr})+'\n')
        assert result.returncode in expected,(arguments,result.returncode,result.stdout[-5000:],result.stderr[-2000:])
        results=[]
        for line in result.stdout.splitlines():
            try:
                row=json.loads(line)
                if row.get('type')=='result':results.append(row)
            except (ValueError,AttributeError):pass
        return results[-1] if results else {}
    def version(folder):
        return json.loads(subprocess.check_output([str(folder/('ShaderixelCli'+SUFFIX)),'version'],env=env))['version']
    def connect(folder,excluded=()):
        state=folder/'UserData/data/Mcp'
        def find():
            for file in state.glob('instance-*.json'):
                try:
                    info=json.loads(file.read_text())
                    if info['pid'] not in excluded:
                        return info,Mcp(info)
                except (ValueError,OSError):pass
        return wait_for(find,180)
    def start(folder):
        log=(root/(folder.name+'.log')).open('ab')
        options={}
        if os.name=='nt':
            startup=subprocess.STARTUPINFO();startup.dwFlags|=subprocess.STARTF_USESHOWWINDOW;startup.wShowWindow=7
            options['startupinfo']=startup
        proc=subprocess.Popen([str(folder/('Shaderixel'+SUFFIX)),'--mcp'],cwd=home,env=env,stdout=log,stderr=log,**options)
        processes.append(proc)
        return proc,connect(folder)
    def tool(client,tool_name,**arguments):
        def ready():
            result=client.tool('shaderixel.'+tool_name,**arguments)
            if result.get('isError'):
                detail=json.loads(result['content'][0]['text'])
                assert detail.get('code') in ('Busy','NotReady'),(tool_name,result)
                return None
            return (result.get('structuredContent') or json.loads(result['content'][0]['text']),)
        return wait_for(ready,120)[0]
    # An installed current copy coexists with both portables.
    installed=root/'installed'
    setup=args.release/(f'Shaderixel-{current}-{PLATFORM}-setup'+('.exe' if os.name=='nt' else '.run'))
    result=subprocess.run([str(setup),'--silent','--dir',str(installed)],env=env,capture_output=True,text=True,timeout=900)
    assert result.returncode==0,result.stdout[-5000:]
    installed_hash=digest(installed/('ShaderixelCli'+SUFFIX))
    installed_receipt=(installed/'_cyinstall/app-install.json').read_bytes()
    pb,(ib,cb)=start(b)
    tool(cb,'document_new',width=40,height=48,name='Copy B document')
    file_b=b/'exports/personal.sxl';tool(cb,'document_save',path=str(file_b))
    close(pb.pid);assert pb.wait(timeout=120)==0
    check('second real application writes its own local settings, MCP state and document',file_b.is_file())
    before_b={str(path.relative_to(b)):digest(path) for path in b.rglob('*') if path.is_file()}
    pa,(ia,ca)=start(a)
    assert version(a)==version(b)==old
    tool(ca,'document_new',width=64,height=48,name='Copy A document')
    file_a=a/'exports/personal.sxl';tool(ca,'document_save',path=str(file_a));project_hash=digest(file_a)
    check('moved real app uses its own UserData and saves an actual document',file_a.stat().st_size>0)
    run(a,'check',expected=(100,102))
    payload=release/f'Shaderixel-{current}-{PLATFORM}-portable-payload.zip'
    original=payload.read_bytes()
    try:
        payload.write_bytes(original+b'altered payload')
        run(a,'update','--download-only',expected=(4,))
    finally:payload.write_bytes(original)
    check('portable download rejects an altered portable_payload by SHA-256')
    # Actual in-application command -> own local engine. No desktop input.
    def open_update_window():
        def menu():
            state=tool(ca,'ui_state',query='Check for updates')
            return next((row for row in state.get('catalog',[]) if row.get('kind')=='menu' and 'updates' in row.get('label','').lower()),None)
        row=wait_for(menu,120)
        tool(ca,'ui_activate',label=row['label'],kind='menu',path=row['path'])
        def button():
            state=tool(ca,'ui_state',query='Open CyInstaller')
            control=next((v for v in state['controls'] if v['label'].split('##')[0]=='Open CyInstaller' and not v['disabled']),None)
            return (state,control) if control else None
        state,control=wait_for(button,60)
        tool(ca,'ui_input',actions=[{'action':'click','id':control['id'],'frame':state['frame']}])
    def window():
        result=subprocess.run(['xdotool','search','--onlyvisible','--name','^Update - Shaderixel'],capture_output=True,text=True,env=env)
        return result.stdout.splitlines()[-1] if result.returncode==0 and result.stdout.strip() else None
    def click(identifier,later):
        result=subprocess.check_output(['xdotool','getwindowgeometry','--shell',identifier],env=env,text=True)
        geo=dict(line.split('=',1) for line in result.splitlines())
        x=int(geo['WIDTH'])-(70 if later else 188);y=int(geo['HEIGHT'])-20
        subprocess.run(['xdotool','mousemove','--window',identifier,str(x),str(y),'click','1'],env=env,check=True)
    try:
        if args.ui_route:
            tool(ca,'layer_add',kind='pixel',name='Save during update')
            assert sys.platform=='linux' and env.get('DISPLAY') and shutil.which('xdotool')
            open_update_window();win=wait_for(window,90);time.sleep(2);click(win,True)
            wait_for(lambda:not window(),60)
            assert pa.poll() is None and version(a)==old
            check('actual application menu opens its local updater; Later keeps app and saved document open')
            open_update_window();win=wait_for(window,90);time.sleep(2);click(win,False)
            def save_prompt():
                state=tool(ca,'ui_state',query='Save')
                (root/'save-prompt-state.json').write_text(json.dumps(state,ensure_ascii=False,indent=2),encoding='utf-8')
                control=next((v for v in state['controls']
                    if v['label'].split('##')[0] in ('Enregistrer','Save') and not v['disabled']),None)
                return (state,control) if control else None
            state,control=wait_for(save_prompt,90)
            try:
                tool(ca,'ui_input',actions=[{'action':'click','id':control['id'],'frame':state['frame']}])
            except (OSError,ConnectionError):
                pass  # Normal shutdown can close MCP before its final response.
            def updated_receipt():
                try:return json.loads((a/'_cyinstall/app-install.json').read_text())['version']==current
                except (OSError,ValueError):return False
            wait_for(updated_receipt,300)
            check('update requests normal application closure and Save preserves the unsaved edit',
                  digest(file_a)!=project_hash)
            project_hash=digest(file_a)
        else:
            run(a,'update','--apply','--wait-pid',pa.pid,'--relaunch','--relaunch-args','--mcp',timeout=600)
        new_info,new_client=connect(a,excluded=(ia['pid'],))
        assert new_info['pid']!=ia['pid'] and version(a)==current
        wait_for(lambda:not(a/'_cyinstall/state/startup.json').exists(),90)
        logs=a/'UserData/logs/shaderixel.log'
        wait_for(lambda:logs.is_file() and ('Updated from '+old) in logs.read_text(errors='replace'),90)
        tool(new_client,'document_open',path=str(file_a))
        info=tool(new_client,'document_info')
        check('new actual process/version relaunches, receives --cy-updated-from, confirms startup and reopens saved project',
              info['width']==64 and info['height']==48 and digest(file_a)==project_hash)
        close(new_info['pid'])
        wait_for(lambda:not list((a/'UserData/data/Mcp').glob(f"instance-{new_info['pid']}.json")),120)
        def move_closed_copy():
            try:a.rename(root/'moved twice portable A');return True
            except PermissionError:return False
        wait_for(move_closed_copy,120);a=root/'moved twice portable A'
        run(a,'rollback','--yes')
        check('rollback after a second move restores previous application and retains document and library',
              version(a)==old and digest(a/'exports/personal.sxl')==project_hash and
              (a/'UserData/data/Templates/personal.sxl').is_file())
        check('other portable copy remains byte-for-byte unchanged',
              before_b=={str(path.relative_to(b)):digest(path) for path in b.rglob('*') if path.is_file()})
        check('installed application remains unchanged and no global app data was used by portables',
              digest(installed/('ShaderixelCli'+SUFFIX))==installed_hash and
              (installed/'_cyinstall/app-install.json').read_bytes()==installed_receipt and
              not (home/'.config/Shaderixel').exists())
    finally:
        for proc in processes:
            if proc.poll() is None:
                try:close(proc.pid);proc.wait(timeout=30)
                except (OSError,subprocess.TimeoutExpired):proc.kill();proc.wait()
    print(f'Portable acceptance: {len(checks)} checks passed; {root}',flush=True)

if __name__=='__main__':main()
