"""Offline regression tests for SDK surface packaging, no editor required."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

from PIL import Image

sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'sdk/examples'))
from paint3d_batch import expand_intent, placement_plan
from surface_tools import run


class SurfaceTests(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root=Path(tmp.name)
        self.tiles=[]
        for i,col in enumerate([(255,10,5),(12,20,255)]):
            folder=self.root/str(i)
            folder.mkdir()
            rows=[]
            for key,color in [('BaseColor',col),('Normal',(128,128,255)),('ORM',(255,128,255))]:
                name=key+'.png'
                Image.new('RGB',(12,12),color).save(folder/name)
                rows.append(dict(role=key,file=name))
            (folder/'sample.sxmat.json').write_text(json.dumps({'textures':rows}),encoding='utf-8')
            self.tiles.append(dict(id=str(i),folder=folder))

    def test_sheets(self):
        for mode in ('trims','decals'):
            dst=self.root/mode
            spec=dict(mode=mode,tiles=self.tiles,size=[64,32],padding=3)
            result=run(spec,dst)
            self.assertEqual(len(result['maps']),3)
            self.assertEqual(result['tiles'][0]['uv'][:2],[3.5/64,3.5/32])
            with Image.open(dst/'BaseColor.png') as im:
                self.assertEqual(im.getpixel((0,0)),(255,10,5,255))
                self.assertEqual(im.getpixel((63,31)),(12,20,255,255))
                self.assertEqual(im.getpixel((31,15)),(255,10,5,255))
                self.assertEqual(im.getpixel((32,16)),(12,20,255,255))
            with self.assertRaises(FileExistsError):
                run(spec,dst)

    def test_native_decal_and_alpha(self):
        src=self.root/'decal'
        src.mkdir()
        Image.new('RGBA',(7,10),(30,70,153,100)).save(src/'decal.png')
        Image.new('RGB',(7,10),(53,53,53)).save(src/'height.png')
        maps=dict(base_color='decal.png')
        (src/'Decal.decal.json').write_text(json.dumps(dict(format='MeshShade.Decal.1',maps=maps)))
        maps.update(height='height.png')
        (src/'Decal.sxdecal.json').write_text(json.dumps(dict(format='Shaderixel.Decal.1',maps=maps)))
        spec=dict(mode='decals',size=[32,32],padding=4,tiles=[dict(id='D',folder=src)])
        out=self.root/'atlas'
        result=run(spec,out)
        self.assertIn('Height',result['maps'])
        with Image.open(out/'BaseColor.png') as im:
            self.assertEqual(im.getpixel((1,1))[3],100)
        maps.update(height='../0/ORM.png')
        (src/'Decal.sxdecal.json').write_text(json.dumps(dict(format='Shaderixel.Decal.1',maps=maps)))
        with self.assertRaises(ValueError):
            run(spec,self.root/'broken')

    def test_invalid_is_atomic(self):
        dst=self.root/'failed'
        for change in (dict(tiles=self.tiles*2),dict(padding=16),dict(mode='other')):
            spec=dict(mode='decals',tiles=self.tiles,size=[32,32],padding=2)
            spec.update(change)
            with self.assertRaises(ValueError):
                run(spec,dst)
            self.assertFalse(dst.exists())

    def test_audit_and_comparison(self):
        folder=self.root/'0'
        normals=folder/'Normal.png'
        Image.new('RGB',(12,12),(0,0,0)).save(normals)
        im=Image.new('RGB',(12,12),(0,0,0))
        im.paste((255,255,255),(0,0,12,1))
        im.save(folder/'BaseColor.png')
        report=run(dict(mode='audit',folder=folder,options=dict(seamless=True)),self.root/'check')
        self.assertEqual(report['maps']['Normal']['badNormalFraction'],1)
        self.assertEqual(report['maps']['BaseColor']['edgeMAE'][0],255)
        self.assertEqual(len(report['warnings']),2)
        ref=self.root/'ref.png'
        Image.new('RGB',(12,12),(3,3,3)).save(ref)
        result=run(dict(mode='compare',reference=ref,candidate=normals),self.root/'diff')
        self.assertEqual((result['mae'],result['rmse']),(3,3))
        with Image.open(self.root/'diff'/'difference.png') as im:
            self.assertEqual(im.getpixel((0,0)),(12,12,12))
        Image.new('RGB',(8,8)).save(ref)
        with self.assertRaises(ValueError):
            run(dict(mode='compare',reference=ref,candidate=normals),self.root/'bad')

    def test_intent(self):
        params=dict(mesh='Raster Plate.fbx',style='space',wear=.3,age=20,seed=12,resolution=4096)
        output=expand_intent(params)
        self.assertEqual(output['id'],'Raster_Plate')
        self.assertEqual(output['generate'],dict(style='space',wear=.3,age=20))
        self.assertIn('mesh',params)
        self.assertEqual(output['bake']['size'],2048)
        self.assertTrue(output['unreal']['shareTextures'])
        ids=['S1','S2']
        self.assertEqual(placement_plan(ids,42),placement_plan(ids[::-1],42)[::-1])
        self.assertNotEqual(placement_plan(ids,43),placement_plan(ids,42))
        for bad in (['S1','s1'],['../case'],[],[42]):
            with self.assertRaises(ValueError):
                placement_plan(bad,42)


if __name__=='__main__':
    unittest.main()
