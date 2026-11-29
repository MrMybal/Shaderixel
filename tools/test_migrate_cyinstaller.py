"""Validate explicit legacy migration without overwriting user files."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from migrate_cyinstaller import migrate

class MigrationTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='shaderixel-migration-')
        self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        self.source=self.root/'legacy';self.source.mkdir()
        self.target=self.root/'portable';self.target.mkdir()
        engine=self.target/'_cyinstall';engine.mkdir()
        (engine/'cyinstall.exe').write_bytes(b'test engine not executed')
        (engine/'portable.json').write_text(json.dumps({'portable_format':1,'app_id':'mrmybal.shaderixel'}))
        self.binding=engine/'app-install.json'
        self.receipt={'schema_version':1,'app_id':'mrmybal.shaderixel','portable':True,'install_dir':'.',
                      'paths':{'config':'UserData/config','data':'UserData/data'}}
        self.binding.write_text(json.dumps(self.receipt))
    def test_backup_local_library_and_existing_target_win(self):
        (self.source/'shaderixel_settings.json').write_text('legacy preferences')
        (self.source/'recent.txt').write_text('old recent')
        (self.source/'project.sxl').write_bytes(b'personal project')
        config=self.target/'UserData/config';config.mkdir(parents=True)
        (config/'shaderixel_settings.json').write_text('new preferences')
        data=self.root/'old-library';(data/'Templates').mkdir(parents=True)
        (data/'Templates/personal.sxl').write_bytes(b'user template')
        backup=self.root/'backup'
        rows=migrate(self.source,self.binding,backup,data)
        self.assertEqual((config/'shaderixel_settings.json').read_text(),'new preferences')
        self.assertEqual((backup/'shaderixel_settings.json').read_text(),'legacy preferences')
        self.assertEqual((config/'recent.txt').read_text(),'old recent')
        self.assertEqual((self.target/'UserData/data/Templates/personal.sxl').read_bytes(),b'user template')
        self.assertFalse((self.target/'project.sxl').exists())
        self.assertEqual((self.source/'project.sxl').read_bytes(),b'personal project')
        self.assertEqual(len(rows),3)
    def test_invalid_library_is_rejected_before_copying_preferences(self):
        (self.source/'recent.txt').write_text('old recent')
        backup=self.root/'backup'
        with self.assertRaises(ValueError):migrate(self.source,self.binding,backup,self.root/'missing')
        self.assertFalse(backup.exists())
        self.assertFalse((self.target/'UserData/config/recent.txt').exists())
    def test_target_escape_rejected_without_writes(self):
        self.receipt['paths']['config']='../outside'
        self.binding.write_text(json.dumps(self.receipt))
        with self.assertRaises(ValueError):migrate(self.source,self.binding,self.root/'backup')
        self.assertFalse((self.root/'outside').exists())
    def test_debian_custom_resources_use_user_data_not_package_files(self):
        self.receipt.update(portable=False, install_dir=str(self.target), package={'type':'deb','name':'mrmybal.shaderixel'})
        self.binding.write_text(json.dumps(self.receipt))
        (self.target/'_cyinstall/portable.json').unlink()
        custom=self.source/'shaders/patterns/personal.png'
        custom.parent.mkdir(parents=True);custom.write_bytes(b'user pattern')
        data=self.root/'xdg-data';config=self.root/'xdg-config'
        with patch.dict('os.environ', {'XDG_DATA_HOME':str(data),'XDG_CONFIG_HOME':str(config)}):
            migrate(self.source,self.binding,self.root/'backup')
        self.assertEqual((data/'Shaderixel/Shaders/patterns/personal.png').read_bytes(),b'user pattern')
        self.assertFalse((self.target/'shaders').exists())

    def test_managed_source_uses_its_recorded_configuration(self):
        old_config=self.root/'old-config';old_config.mkdir()
        (old_config/'recent.txt').write_text('managed recent')
        (self.source/'_cyinstall').mkdir()
        (self.source/'_cyinstall/app-install.json').write_text(json.dumps(
            {'app_id':'mrmybal.shaderixel','paths':{'config':str(old_config)}}))
        migrate(self.source,self.binding,self.root/'backup')
        self.assertEqual((self.target/'UserData/config/recent.txt').read_text(),'managed recent')

if __name__=='__main__':unittest.main(verbosity=2)
