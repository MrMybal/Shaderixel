#pragma once
// Editor Python that replaces the content of textures already used by an Unreal project.
// The text is constant: what to replace is read from cartes.json, beside it. Python 2.7 for UE 4.25.
namespace sx {

inline constexpr char kUnrealTextureScript[] = R"PY("""Replace the content of textures an Unreal project already uses. Names, links and settings stay.

In the open editor:   py "<this file>"
Without a window:     python Textures.py --project <file.uproject> [--engine <Unreal folder>]
Back to before:       python Textures.py --revert     (close Unreal first)

Every texture is checked before the first one is touched, and nothing is saved unless all of them are right.
The files as they were are kept in avant/, what was done is written in resultat.json.
"""
from __future__ import print_function
import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
BEFORE = os.path.join(HERE, 'avant')
KEPT = os.path.join(BEFORE, 'avant.json')
RESULT = os.path.join(HERE, 'resultat.json')
SETTINGS = ('srgb', 'compression_settings', 'compression_no_alpha', 'lod_group', 'lod_bias', 'mip_gen_settings', 'never_stream',
            'virtual_texture_streaming', 'max_texture_size', 'power_of_two_mode', 'address_x', 'address_y', 'filter', 'flip_green_channel',
            'adjust_brightness', 'adjust_brightness_curve', 'adjust_vibrance', 'adjust_saturation', 'adjust_rgb_curve', 'adjust_hue',
            'adjust_min_alpha', 'adjust_max_alpha')


def read(path):
    with io.open(path, encoding='utf8') as f:
        return json.load(f)


def write(path, value):
    with io.open(path, 'w', encoding='utf8') as f:
        f.write(u'' + json.dumps(value, indent=2, sort_keys=True))


def digest(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def fits(seen, size, limit):
    """Whether a texture shown as seen can hold a map of this size. An open editor counts the limit of the texture, a run without a window does not."""
    if list(seen) == list(size):
        return True
    while limit and max(size) > limit:
        size = [max(1, n // 2) for n in size]
    return list(seen) == list(size)


def update():
    import unreal
    assets = unreal.EditorAssetLibrary
    request = read(os.path.join(HERE, 'cartes.json'))
    kept = read(KEPT) if os.path.exists(KEPT) else {}
    done = read(RESULT).get('textures', {}) if os.path.exists(RESULT) else {}

    def settings(tex):
        found = {}
        for name in SETTINGS:
            try:
                found[name] = tex.get_editor_property(name)
            except Exception:  # not in this version of the engine
                pass
        return found

    def size(tex):
        return [tex.blueprint_get_size_x(), tex.blueprint_get_size_y()]

    def alpha(tex):
        """Whether the alpha of the source is used. None when this version of the engine cannot tell."""
        try:
            low, high = tex.compute_texture_source_channel_min_max()
            return low.a < .999
        except Exception:
            return None

    def disk(tex, path):
        if hasattr(unreal.SystemLibrary, 'get_system_path'):
            return os.path.abspath(unreal.SystemLibrary.get_system_path(tex))
        if not path.startswith('/Game/'):
            raise RuntimeError(path + ': this version of the engine only replaces textures under /Game')
        return os.path.abspath(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir()) + path[len('/Game/'):] + '.uasset')

    # 1. Look at everything, touch nothing.
    unsaved = set(str(p.get_name()) for p in unreal.EditorLoadingAndSavingUtils.get_dirty_content_packages())
    jobs, wrong = [], []
    for key, entry in sorted(request['maps'].items()):
        path = request['folder'] + '/' + entry['asset']
        tex = assets.load_asset(path) if assets.does_asset_exist(path) else None
        if not isinstance(tex, unreal.Texture2D):
            wrong.append(path + ': no such texture')
            continue
        now = settings(tex)
        limit = now.get('max_texture_size', 0)
        job = dict(key=key, path=path, tex=tex, settings=now, before=size(tex), alpha=alpha(tex), want=entry['size'], limit=limit,
                   disk=disk(tex, path), png=os.path.join(HERE, entry['file']), asset=entry['asset'])
        if now['srgb'] != entry['srgb']:
            wrong.append('%s: srgb is %s in the project and %s in the names file' % (path, now['srgb'], entry['srgb']))
        if not fits(job['before'], job['want'], limit) and not request['allow_resize']:
            wrong.append('%s: %dx%d in the project, %dx%d in the new map (allow_resize accepts it)' % tuple([path] + job['before'] + job['want']))
        if job['alpha'] and entry['channels'] < 4:
            wrong.append(path + ': the texture has an alpha channel, the new map has none (give it with alpha)')
        if path in unsaved:
            wrong.append(path + ': has unsaved changes in the editor')
        if not os.path.isfile(job['disk']):
            wrong.append(path + ': file not found, ' + job['disk'])
        elif not os.access(job['disk'], os.W_OK):
            wrong.append(path + ': read-only file, ' + job['disk'])
        elif path in kept and digest(job['disk']) not in (kept[path]['sha256'], done.get(path, {}).get('sha256')):
            wrong.append(path + ': changed since this folder was used, make a new one')
        jobs.append(job)
    if wrong:
        raise RuntimeError('Nothing was changed. ' + '; '.join(wrong))

    # 2. Keep the files as they were.
    if not os.path.isdir(BEFORE):
        os.makedirs(BEFORE)
    for job in jobs:
        if job['path'] not in kept:
            copy = os.path.join(BEFORE, job['asset'] + os.path.splitext(job['disk'])[1])
            shutil.copy2(job['disk'], copy)
            kept[job['path']] = dict(file=job['disk'], copy=os.path.basename(copy), sha256=digest(copy), size=job['before'], alpha=job['alpha'],
                                     settings=dict((k, str(v)) for k, v in job['settings'].items()))
    write(KEPT, kept)

    # 3. New content in memory, same settings, checked.
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    for job in jobs:
        task = unreal.AssetImportTask()
        for name, value in (('filename', job['png']), ('destination_path', request['folder']), ('destination_name', job['asset']), ('automated', True),
                            ('replace_existing', True), ('replace_existing_settings', False), ('save', False), ('factory', unreal.TextureFactory())):
            try:
                task.set_editor_property(name, value)
            except Exception:
                if name != 'replace_existing_settings':  # UE 5 only
                    raise
        tools.import_asset_tasks([task])
        tex = assets.load_asset(job['path'])
        if not isinstance(tex, unreal.Texture2D):
            raise RuntimeError(job['path'] + ': the import gave no texture')
        put_back = [name for name, value in job['settings'].items() if tex.get_editor_property(name) != value]
        for name in put_back:
            tex.set_editor_property(name, job['settings'][name])
        still = [name for name, value in job['settings'].items() if tex.get_editor_property(name) != value]
        if still:
            raise RuntimeError(job['path'] + ': settings lost, ' + ', '.join(still))
        if not fits(size(tex), job['want'], job['limit']):
            raise RuntimeError('%s: %dx%d after the import, %dx%d expected' % tuple([job['path']] + size(tex) + job['want']))
        if job['alpha'] and alpha(tex) is False:
            raise RuntimeError(job['path'] + ': the alpha channel is lost')
        job.update(tex=tex, put_back=sorted(put_back))

    # 4. All of them are right: save.
    report = {}
    try:
        for job in jobs:
            job['saving'] = True
            if not assets.save_loaded_asset(job['tex'], False):
                raise RuntimeError('Cannot save ' + job['path'])
            report[job['path']] = dict(map=job['key'], file=job['disk'], sha256=digest(job['disk']), size_before=job['before'], size=size(job['tex']),
                                       alpha=alpha(job['tex']), settings_put_back=job['put_back'],
                                       settings=dict((k, str(job['tex'].get_editor_property(k))) for k in job['settings']))
    except Exception:
        for job in jobs:
            if job.get('saving'):
                shutil.copy2(os.path.join(BEFORE, kept[job['path']]['copy']), job['disk'])
        raise
    return report


def in_unreal():
    import unreal
    token = os.environ.get('SHADERIXEL_RUN', '')
    try:
        report = update()
        write(RESULT, dict(ok=True, run=token, textures=report))
        for path, entry in sorted(report.items()):
            unreal.log('Shaderixel: %s replaced, %dx%d' % tuple([path] + entry['size']))
    except Exception as e:
        old = read(RESULT).get('textures', {}) if os.path.exists(RESULT) else {}
        write(RESULT, dict(ok=False, run=token, error=str(e), textures=old))
        unreal.log_error(traceback.format_exc())


def engine_of(project):
    """Folder of the engine the project names, from the registry of the Epic launcher."""
    name = read(project).get('EngineAssociation', '')
    if sys.platform != 'win32' or not name:
        return None
    import winreg
    for root, key, value in ((winreg.HKEY_LOCAL_MACHINE, 'SOFTWARE\\EpicGames\\Unreal Engine\\' + name, 'InstalledDirectory'),
                             (winreg.HKEY_CURRENT_USER, 'Software\\Epic Games\\Unreal Engine\\Builds', name)):
        try:
            with winreg.OpenKey(root, key) as k:
                return winreg.QueryValueEx(k, value)[0]
        except OSError:
            pass
    return None


def without_window(project, engine):
    project = os.path.abspath(project)
    engine = engine or engine_of(project)
    if not engine:
        return 'Unreal not found for this project: give its folder with --engine'
    names = [os.path.join('Win64', 'UnrealEditor-Cmd.exe'), os.path.join('Win64', 'UE4Editor-Cmd.exe'), os.path.join('Linux', 'UnrealEditor-Cmd'), os.path.join('Linux', 'UnrealEditor')]
    editor = next((p for p in (os.path.join(engine, 'Engine', 'Binaries', n) for n in names) if os.path.isfile(p)), None)
    if not editor:
        return 'No Unreal editor in ' + engine
    # Some shells forbid programs of the current folder, which Unreal needs for its own tools.
    env = dict((k, v) for k, v in os.environ.items() if k.lower() != 'nodefaultcurrentdirectoryinexepath')
    env['SHADERIXEL_RUN'] = token = hashlib.sha256(os.urandom(16)).hexdigest()
    log = os.path.join(HERE, 'unreal.log')
    code = subprocess.call([editor, project, '-run=pythonscript', '-script=' + os.path.abspath(__file__), '-EnablePlugins=PythonScriptPlugin,EditorScriptingUtilities',
                            '-unattended', '-nosplash', '-nullrhi', '-nopause', '-nosound', '-abslog=' + log], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    result = read(RESULT) if os.path.exists(RESULT) else {}
    if result.get('run') != token:
        return 'Unreal ended (code %s) without a result, see %s' % (code, log)
    if not result['ok']:
        return result['error']
    for path, entry in sorted(result['textures'].items()):
        print('%s: %dx%d, settings kept' % tuple([path] + entry['size']))
    return None


def revert(force):
    if not os.path.exists(KEPT):
        return 'Nothing to put back: this folder was never used'
    done = read(RESULT).get('textures', {}) if os.path.exists(RESULT) else {}
    kept = read(KEPT)
    for path, entry in kept.items():
        if digest(os.path.join(BEFORE, entry['copy'])) != entry['sha256']:
            return path + ': the kept file is damaged'
        if not force and os.path.exists(entry['file']) and digest(entry['file']) not in (entry['sha256'], done.get(path, {}).get('sha256')):
            return path + ': changed since the update. --force puts the old file back all the same'
    for path, entry in sorted(kept.items()):
        shutil.copy2(os.path.join(BEFORE, entry['copy']), entry['file'])
        print(path + ': as before')
    return None


def main():
    import argparse
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--project', help='.uproject file')
    parser.add_argument('--engine', help='Unreal folder, the one that contains Engine')
    parser.add_argument('--revert', action='store_true', help='put the textures back as they were')
    parser.add_argument('--force', action='store_true', help='with --revert: even over later changes')
    args = parser.parse_args()
    if not args.revert and not args.project:
        parser.error('--project or --revert')
    problem = revert(args.force) if args.revert else without_window(args.project, args.engine)
    if problem:
        print(problem, file=sys.stderr)
    return 1 if problem else 0


try:
    import unreal
except ImportError:
    unreal = None
if unreal:
    in_unreal()
elif __name__ == '__main__':
    sys.exit(main())
)PY";

}  // namespace sx
