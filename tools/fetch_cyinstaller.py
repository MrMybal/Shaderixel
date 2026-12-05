"""Fetch and verify the pinned published CyInstaller engine, without exposing Git credentials."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import urllib.parse
import urllib.request
import zipfile

ROOT=Path(__file__).resolve().parents[1]
CACHE=ROOT/'.cyinstaller/.cache'

def sha256(path):
    digest=hashlib.sha256()
    with Path(path).open('rb') as source:
        for chunk in iter(lambda:source.read(1024*1024),b''):digest.update(chunk)
    return digest.hexdigest()

def engine(platform, directory=None):
    lock=json.loads((ROOT/'.cyinstaller/engine-lock.json').read_text(encoding='utf-8'))
    name='cyinstall-'+platform+'.zip'
    asset=lock['assets'][name]
    version_cache=CACHE/lock['tag']
    archive=version_cache/name
    version_cache.mkdir(parents=True,exist_ok=True)
    if not archive.is_file():
        class Redirect(urllib.request.HTTPRedirectHandler):
            def redirect_request(self,request,fp,code,msg,headers,url):
                result=super().redirect_request(request,fp,code,msg,headers,url)
                if result and urllib.parse.urlsplit(url).hostname!=urllib.parse.urlsplit(request.full_url).hostname:
                    result.remove_header('Authorization')
                return result
        headers={'User-Agent':'Shaderixel-release','Accept':'application/octet-stream'}
        url=asset.get('api_url',asset['url'])
        if urllib.parse.urlsplit(url).hostname=='api.github.com':
            auth=subprocess.run(['git','-c','safe.directory='+ROOT.as_posix(),'credential','fill'],
                input='protocol=https\nhost=github.com\n\n',text=True,capture_output=True,
                env={**os.environ,'GIT_TERMINAL_PROMPT':'0','GCM_INTERACTIVE':'never'},cwd=ROOT)
            fields=dict(line.split('=',1) for line in auth.stdout.splitlines() if '=' in line)
            if fields.get('password'):headers['Authorization']='Bearer '+fields['password']
        with urllib.request.build_opener(Redirect()).open(urllib.request.Request(url,headers=headers),timeout=120) as response:
            data=response.read()
        if hashlib.sha256(data).hexdigest()!=asset['sha256']:raise ValueError('CyInstaller download SHA-256 mismatch')
        archive.write_bytes(data)
    if sha256(archive)!=asset['sha256']:raise ValueError('Pinned CyInstaller archive was modified')
    destination=Path(directory).resolve() if directory else version_cache/platform
    destination.mkdir(parents=True,exist_ok=True)
    suffix='.exe' if platform.startswith('win-') else ''
    with zipfile.ZipFile(archive) as package:
        for binary in ('cyinstall'+suffix,'cyinstall-ui'+suffix):
            content=package.read(binary)
            target=destination/binary
            if target.is_file():
                if sha256(target)!=hashlib.sha256(content).hexdigest():raise ValueError('Engine differs from the pinned published binary: '+str(target))
            elif directory:
                raise ValueError('Missing verified engine: '+str(target))
            else:target.write_bytes(content)
            if os.name!='nt':target.chmod(0o755)
    return destination

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--platform',choices=('win-x64','linux-x64'),default='win-x64' if os.name=='nt' else 'linux-x64')
    args=parser.parse_args()
    print(engine(args.platform))

if __name__=='__main__':main()
