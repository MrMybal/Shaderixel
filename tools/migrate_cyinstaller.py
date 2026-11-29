"""Copy legacy Shaderixel preferences into a managed installation, preserving an external backup.

Run after closing both application copies. Existing target files win; no uninstaller is run.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil

CONFIG_FILES = ('shaderixel_settings.json', 'shaderixel_actions.json', 'plugins_settings.json',
                'plugins_disabled.txt', 'recent.txt', 'effect_recent.txt', 'effect_favorites.txt', 'explorer.json', 'shaderixel_search.json')


def migrate(source, binding, backup, user_data=None):
    source, binding, backup = map(lambda p: Path(p).resolve(), (source, binding, backup))
    info = json.loads(binding.read_text(encoding='utf-8-sig'))
    if info['app_id'] != 'mrmybal.shaderixel' or info['schema_version'] != 1:
        raise ValueError('Not a Shaderixel CyInstaller binding')
    portable=info.get('portable') is True
    deb=info.get('package', {}).get('type') == 'deb'
    installed = binding.parent.parent if portable else Path(info['install_dir']).resolve()
    if binding != installed / '_cyinstall/app-install.json':
        raise ValueError('Binding must belong to the target installation')
    if not any((installed/'_cyinstall'/name).is_file() for name in ('cyinstall.exe','cyinstall')):
        raise ValueError('Missing installed engine; repair the installation first')
    if source == installed or source.is_relative_to(installed) or installed.is_relative_to(source):
        raise ValueError('Legacy and managed installation roots must be distinct')
    if backup.exists() or backup.is_relative_to(source) or backup.is_relative_to(installed):
        raise ValueError('Use a fresh backup outside both installation roots')
    def target_path(value):
        path=(installed/Path(value)).resolve() if portable else Path(value).resolve()
        if portable and (Path(value).is_absolute() or path==installed or not path.is_relative_to(installed)):
            raise ValueError('Portable data path escapes its root')
        return path
    if portable:
        marker=json.loads((installed/'_cyinstall/portable.json').read_text(encoding='utf-8'))
        if info['install_dir']!='.' or marker.get('portable_format')!=1 or marker.get('app_id')!=info['app_id']:
            raise ValueError('Invalid portable binding')
    if not portable and deb:
        home=Path.home()
        def xdg(name, fallback):
            value=Path(os.environ.get(name, str(home/fallback)))
            return value if value.is_absolute() else home/fallback
        info['paths']={'config': str(xdg('XDG_CONFIG_HOME','.config')/'Shaderixel'),
                       'data': str(xdg('XDG_DATA_HOME','.local/share')/'Shaderixel')}
    config = target_path(info['paths']['config'])
    shader_target = target_path(info['paths']['data']) / 'Shaders' if deb else installed / 'shaders'
    target_data=target_path(info['paths']['data']) if user_data is not None else None
    if user_data is not None:
        user_data=Path(user_data).resolve()
        if (not user_data.is_dir() or backup.is_relative_to(user_data) or
                target_data.is_relative_to(user_data) or user_data.is_relative_to(target_data)):
            raise ValueError('User data, backup and destination must be distinct, non-nested directories')
        data_candidates=[p for p in user_data.rglob('*') if p.is_file() or p.is_symlink()]
        if any(p.is_symlink() or not p.resolve().is_relative_to(user_data) for p in data_candidates):
            raise ValueError('User data contains a link outside its source directory')
    else:
        data_candidates=[]
    source_config=source
    old_binding=source/'_cyinstall/app-install.json'
    if old_binding.is_file():
        old=json.loads(old_binding.read_text(encoding='utf-8-sig'))
        if old.get('app_id')==info['app_id']:
            value=Path(old['paths']['config'])
            source_config=(source/value).resolve() if old.get('portable') else value.resolve()
    candidates = [source_config / name for name in CONFIG_FILES]
    candidates += list(source_config.glob('shaderixel_layout*.ini'))
    for directory in ('swatches', 'layouts'):
        if (source_config / directory).is_dir():
            candidates += [p for p in (source_config / directory).rglob('*') if p.is_file()]
    for pattern in ('shaders/effects/user_*', 'shaders/effects/blend_user_*', 'shaders/brushes/user_*', 'shaders/brushes/abr_*', 'shaders/patterns/*'):
        candidates += [p for p in source.glob(pattern) if p.is_file()]
    candidates += [p for p in (source/'shaders/brushes/textures/abr').rglob('*') if p.is_file()]
    if any(p.is_symlink() or not (p.resolve().is_relative_to(source) or p.resolve().is_relative_to(source_config)) for p in candidates):
        raise ValueError('Legacy configuration contains an escaping link')
    backup.mkdir(parents=True)
    records = []
    for path in sorted(set(candidates)):
        if not path.is_file():
            continue
        relative = path.relative_to(source) if path.is_relative_to(source) else path.relative_to(source_config)
        saved = backup / relative
        saved.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, saved)
        target = shader_target / Path(*relative.parts[1:]) if relative.parts[0] == 'shaders' else config / relative
        copied = not target.exists()
        if copied:
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(saved, target)
        records.append({'file': relative.as_posix(), 'copied': copied,
                        'sha256': hashlib.sha256(saved.read_bytes()).hexdigest()})
    for path in sorted(data_candidates):
        if not path.is_file():continue
        relative=path.relative_to(user_data)
        saved=backup/'user-data'/relative
        saved.parent.mkdir(parents=True,exist_ok=True)
        shutil.copy2(path,saved)
        target=target_data/relative
        copied=not target.exists()
        if copied:
            target.parent.mkdir(parents=True,exist_ok=True)
            shutil.copy2(saved,target)
        records.append({'file':'user-data/'+relative.as_posix(),'copied':copied,
                        'sha256':hashlib.sha256(saved.read_bytes()).hexdigest()})
    (backup / 'migration-report.json').write_text(json.dumps(records, indent=2) + '\n', encoding='utf-8')
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--from', dest='source', required=True, type=Path)
    parser.add_argument('--binding', required=True, type=Path)
    parser.add_argument('--backup', required=True, type=Path)
    parser.add_argument('--from-user-data', type=Path, help='Explicit legacy user-library folder to copy into the new managed data directory')
    args = parser.parse_args()
    records = migrate(args.source, args.binding, args.backup,args.from_user_data)
    print(json.dumps({'backedUp': len(records), 'copied': sum(row['copied'] for row in records),
                      'backup': str(args.backup.resolve())}))


if __name__ == '__main__':
    main()
