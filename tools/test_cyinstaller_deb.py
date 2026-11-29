"""Isolated actual .deb lifecycle; run as root under Xvfb in the test WSL.
Refuses any existing Shaderixel package or /opt directory. Keeps user data.
"""
import argparse,hashlib,json,os,pwd,shutil,signal,subprocess,sys,tempfile
from pathlib import Path
sys.path.insert(0,str(Path(__file__).parent/'mcp'))
from test_shaderixel_mcp import Mcp,wait_for
APP='mrmybal.shaderixel'
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('release','baseline-release','output'):p.add_argument('--'+name,required=True,type=Path)
    p.add_argument('--private-network-fixture',action='store_true',help=argparse.SUPPRESS)
    p.add_argument('--user',default='cyberalien');a=p.parse_args()
    assert sys.platform=='linux' and os.geteuid()==0 and os.environ.get('DISPLAY')
    if not a.private_network_fixture:
        os.environ['SHADERIXEL_DEB_PARENT_MOUNT_NS']=os.readlink('/proc/self/ns/mnt')
        os.execv('/usr/bin/unshare',['unshare','--mount','--net','--fork',
            '--propagation','private','xvfb-run','-a',sys.executable,str(Path(__file__).resolve()),*sys.argv[1:],'--private-network-fixture'])
    assert os.readlink('/proc/self/ns/mnt')!=os.environ['SHADERIXEL_DEB_PARENT_MOUNT_NS']
    install=Path('/opt')/APP
    status=subprocess.run(['dpkg-query','-s',APP],capture_output=True,text=True)
    assert 'Status: install ok installed' not in status.stdout,'Existing package: no changes made'
    assert not install.exists(),'Existing /opt directory: no changes made'
    publisher=Path('/etc/apt/sources.list.d')/(APP+'.sources')
    assert not publisher.exists()
    root=Path(tempfile.mkdtemp(prefix='shaderixel-deb-'));root.chmod(0o755)
    user=pwd.getpwnam(a.user)
    home=root/'user-home';home.mkdir();os.chown(home,user.pw_uid,user.pw_gid)
    admin=root/'root-home';admin.mkdir()
    fixtures=root/'releases/MrMybal/Shaderixel';fixtures.mkdir(parents=True)
    version=json.loads((a.release/'update.json').read_text())['version']
    previous=json.loads((a.baseline_release/'update.json').read_text())['version']
    for source,ver in ((a.release,version),(a.baseline_release,previous)):
        target=fixtures/('v'+ver);target.mkdir()
        for name in ('update.json','cyinstaller.json','cyinstall-linux-x64.zip',f'Shaderixel-{ver}-linux-x64.deb'):
            shutil.copy2(source/name,target/name)
    env=dict(os.environ,HOME=str(admin),CYI_RELEASES_DIR=str(root/'releases'),
             XDG_CONFIG_HOME=str(admin/'.config'),XDG_DATA_HOME=str(admin/'.local/share'),
             XDG_CACHE_HOME=str(admin/'.cache'),XDG_STATE_HOME=str(admin/'.local/state'))
    for key in ('CYI_SANDBOX','SHADERIXEL_MCP_STATE_DIR','CYINSTALLER_SIGNING_KEY','CYINSTALLER_ROTATE_FROM_KEY'):env.pop(key,None)
    for key in ('CYI_RELEASES_DIR','http_proxy','https_proxy','all_proxy','HTTP_PROXY','HTTPS_PROXY','ALL_PROXY'):env.pop(key,None)
    user_env=dict(env,HOME=str(home),XDG_CONFIG_HOME=str(home/'.config'),XDG_DATA_HOME=str(home/'.local/share'),
                  XDG_CACHE_HOME=str(home/'.cache'),XDG_STATE_HOME=str(home/'.local/state'),USER=user.pw_name,LOGNAME=user.pw_name,
                  SDL_VIDEODRIVER='x11')
    if os.environ.get('XAUTHORITY'):
        auth=home/'.Xauthority';shutil.copy2(os.environ['XAUTHORITY'],auth)
        os.chown(auth,user.pw_uid,user.pw_gid);auth.chmod(0o600);user_env['XAUTHORITY']=str(auth)
    config=home/'.config/Shaderixel';config.mkdir(parents=True)
    for folder in (config,config.parent):os.chown(folder,user.pw_uid,user.pw_gid)
    settings=config/'shaderixel_settings.json'
    settings.write_text(json.dumps({'ai':{'mcpProfile':'free'},'updates':{'checkAtStartup':False,'includePrereleases':True}}))
    os.chown(settings,user.pw_uid,user.pw_gid)
    projects=home/'projects';projects.mkdir();os.chown(projects,user.pw_uid,user.pw_gid)
    checks=[];processes=[];owns=False
    def check(name,condition=True):
        assert condition,name
        checks.append(name);print('PASS: '+name,flush=True)
        a.output.write_text(json.dumps({'root':str(root),'checks':checks},indent=2)+'\n')
    def run(exe,*args,expected=(0,)):
        r=subprocess.run([str(exe),*map(str,args)],env=env,capture_output=True,text=True,timeout=900)
        with (root/'commands.jsonl').open('a') as log:log.write(json.dumps({'argv':[str(exe),*map(str,args)],'code':r.returncode,'stdout':r.stdout,'stderr':r.stderr})+'\n')
        assert r.returncode in expected,(args,r.returncode,r.stdout[-5000:],r.stderr[-3000:])
        return r
    def engine(*args,expected=(0,)):return run(install/'_cyinstall/cyinstall','--json','--scope','machine',*args,expected=expected)
    def actual_version():return json.loads(subprocess.check_output([str(install/'ShaderixelCli'),'version'],env=user_env))['version']
    def launch():
        def demote():
            os.initgroups(user.pw_name,user.pw_gid);os.setgid(user.pw_gid);os.setuid(user.pw_uid)
        log=(root/'application.log').open('ab')
        proc=subprocess.Popen([str(install/'Shaderixel'),'--mcp'],cwd=home,env=user_env,stdout=log,stderr=log,preexec_fn=demote)
        processes.append(proc)
        descriptor=home/'.local/share/Shaderixel/Mcp'/f'instance-{proc.pid}.json'
        def connected():
            assert proc.poll() is None,proc.returncode
            return json.loads(descriptor.read_text()) if descriptor.is_file() else None
        info=wait_for(connected,180);assert descriptor.stat().st_uid==user.pw_uid and 'token' not in info
        return proc,Mcp(info)
    def tool(client,tool_name,**args):
        r=client.tool('shaderixel.'+tool_name,**args);assert not r.get('isError'),r
        return r.get('structuredContent') or json.loads(r['content'][0]['text'])
    def stop(proc):proc.send_signal(signal.SIGTERM);assert proc.wait(timeout=120)==0
    apt=['-y','-o','DPkg::Lock::Timeout=180']
    from test_github_fixture import GitHubFixture
    fixture=GitHubFixture(root,root/'releases','MrMybal/Shaderixel')
    try:
        owns=True
        run('apt-get',*apt,'--no-remove','install',fixtures/('v'+previous)/f'Shaderixel-{previous}-linux-x64.deb')
        check('APT installs actual baseline .deb without a publisher repository',actual_version()==previous and not publisher.exists())
        receipt=json.loads((install/'_cyinstall/app-install.json').read_text())
        assert receipt['package']['type']=='deb' and receipt['package']['name']==APP
        assert json.loads((install/'_cyinstall/cyinstaller.json').read_text())['signing']=={'mode':'github'}
        proc,client=launch();tool(client,'document_new',width=72,height=48,name='Debian user document')
        tool(client,'layer_add',kind='pixel',name='User layer')
        personal=projects/'personal.sxl';tool(client,'document_save',path=str(personal));stop(proc)
        original=hashlib.sha256(personal.read_bytes()).hexdigest()
        check('unprivileged actual app saves a user-owned document and XDG settings',
              personal.stat().st_uid==user.pw_uid and settings.stat().st_uid==user.pw_uid)
        engine('check',expected=(100,102))
        package=fixtures/('v'+version)/f'Shaderixel-{version}-linux-x64.deb';raw=package.read_bytes()
        try:
            package.write_bytes(raw+b'altered package');engine('update','--download-only',expected=(4,))
        finally:package.write_bytes(raw)
        check('Debian update rejects an altered package by SHA-256')
        engine('update','--download-only',expected=(102,));engine('update','--apply')
        check('local engine installs the verified GitHub .deb through APT',actual_version()==version)
        proc,client=launch();tool(client,'document_open',path=str(personal));info=tool(client,'document_info');stop(proc)
        check('normal user reopens the same document and keeps update preferences after package upgrade',
              info['width']==72 and info['height']==48 and hashlib.sha256(personal.read_bytes()).hexdigest()==original
              and not json.loads(settings.read_text())['updates']['checkAtStartup'])
        engine('confirm');engine('rollback','--yes')
        check('engine rollback restores the previous .deb and keeps user data',
              actual_version()==previous and hashlib.sha256(personal.read_bytes()).hexdigest()==original)
        engine('verify');run('apt-get',*apt,'remove',APP);owns=False
        check('APT uninstall preserves user-owned settings and project without adding a publisher repository',
              settings.is_file() and personal.is_file() and not publisher.exists() and not (install/'Shaderixel').exists())
        print('Debian acceptance completed: '+str(len(checks))+' checks; '+str(root),flush=True)
    finally:
        for proc in processes:
            if proc.poll() is None:
                proc.send_signal(signal.SIGTERM)
                try:proc.wait(timeout=30)
                except subprocess.TimeoutExpired:proc.kill();proc.wait()
        if owns:run('apt-get',*apt,'remove',APP)
        fixture.close()
if __name__=='__main__':main()
