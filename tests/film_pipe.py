#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Plan real render commands without starting FFmpeg, OpenGL or an encoder."""
import contextlib
import io
import json
import runpy
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

# These --plan calls only require a real, resolvable file. Python installed via
# the Microsoft Store can report an App Execution Alias that rejects strict resolution.
PLACEHOLDER_FILE = str(Path(__file__).resolve())
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.dont_write_bytecode = True
from tools import film  # noqa: E402
from tools.inspect_scene import SceneError, inspect_scene  # noqa: E402


def value(args, key):
    if args.count(key) != 1:
        raise AssertionError('Expected exactly one ' + key)
    return args[args.index(key)+1]


def plan(*argv):
    out = io.StringIO()
    args = ['film.py', PLACEHOLDER_FILE, 'out for tests only.mp4', '--plan', *argv]
    with patch.object(sys, 'argv', args), patch.object(film.shutil, 'which', return_value='ffmpeg'), \
            patch.object(film.subprocess, 'Popen', side_effect=AssertionError('unexpected process')), \
            contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
        film.main()
    return json.loads(out.getvalue())


class FilmPipe(unittest.TestCase):
    def test_preserve_default(self):
        p = plan()
        a, e = p['renderer'], p['encoder']
        self.assertEqual(value(a, '--path'), 'packed')
        self.assertEqual(value(a, '--spp'), '24')
        self.assertEqual(value(a, '--shutter'), '3')
        self.assertEqual(value(e, '-pixel_format'), 'rgba')
        self.assertEqual(value(e, '-c:v'), 'libx264')
        self.assertNotIn('--pose-ahead', a)
        self.assertNotIn('--motion-window', a)
        self.assertNotIn('--pipe-nv12', a)
        self.assertEqual(p['bytes_per_frame'], 1280*720*4)
        self.assertIsNone(p['source_poses'])

    def test_opengl_cuda_filter(self):
        for mode in ('oidn', 'cuda', 'shared'):
            with self.subTest(mode=mode):
                with self.assertRaises(SystemExit):
                    plan('--filter', mode)
                p = plan('--filter', mode, '--oidn-lib', PLACEHOLDER_FILE, '--path', 'film')
                self.assertEqual(value(p['renderer'], '--filter'), mode)
                self.assertEqual(Path(value(p['renderer'], '--oidn-lib')), Path(PLACEHOLDER_FILE).resolve())

    def test_stream(self):
        # The stream is independent of the renderer. Use the actual Forge scene format.
        make = runpy.run_path(str(ROOT / 'examples' / 'scene.py'))['scene']
        for shutter in range(1, 16, 2):
            with self.subTest(shutter=shutter):
                f = io.BytesIO()
                make(f, 3, shutter)
                f.seek(0)
                data = inspect_scene(f, shutter, 3)
                p = plan('--input', 'scene with spaces.forge', '--frames', '3', '--shutter', str(shutter),
                         '--path', 'film', '--pipe-nv12', '--start', '238', '--stats-json', 'film-test.json')
                a = p['renderer']
                self.assertEqual(value(a, '--input'), 'scene with spaces.forge')
                self.assertEqual(value(a, '--shutter'), str(shutter))
                self.assertEqual(value(a, '--spp'), str(max(5, shutter)))
                self.assertEqual(value(a, '--out'), '-')
                self.assertEqual(value(a, '--start'), '238')
                self.assertEqual(value(a, '--stats-json'), 'film-test.json')
                self.assertEqual(p['source_poses'], data['poses'])
                self.assertIn('--pose-ahead', a)
                self.assertIn('--pipe-nv12', a)
                self.assertEqual(value(p['encoder'], '-c:v'), 'libx264')
                self.assertEqual(value(p['encoder'], '-pix_fmt'), 'yuv420p')
                self.assertNotIn('-vf', p['encoder'])
                if shutter>1:
                    self.assertNotEqual(data['last_center_camera'], data['last_camera'])
                with self.assertRaises(SceneError):
                    inspect_scene(io.BytesIO(f.getvalue()[:-1]), shutter, 3)

    def test_uhd_video(self):
        p = plan('--scene','meridian','--path','film','--width','3840','--height','2160','--fps','60',
                 '--frames','180','--batch','3','--nvenc','--pipe-nv12')
        a, e = p['renderer'], p['encoder']
        self.assertEqual(p['bytes_per_frame'],12441600)
        for k, v in (('--path','film'),('--shutter','5'),('--spp','5'),('--motion-window','8'),
                     ('--rows','176'),('--upload','ring'),('--flush','phase')):
            self.assertEqual(value(a,k),v)
        for k in ('--refit','--sequence','--pose-ahead','--pipe-nv12'):
            self.assertEqual(a.count(k),1)
        for k, v in (('-c:v','h264_nvenc'),('-pix_fmt','nv12'),('-pixel_format','nv12'),
                     ('-framerate','60'),('-g','60'),('-bf','2'),('-qp','16'),('-video_size','3840x2160')):
            self.assertEqual(value(e,k),v)
        self.assertNotIn('-vf',e)
        self.assertIn('chroma_sample_loc_type=1',value(e,'-bsf:v'))
        self.assertEqual(e.count('center'),2)

    def test_ten_bits(self):
        look = 'smear=0,grain=.5'
        for flags, codec, fmt in (((), 'libx265', 'yuv420p10le'), (('--nvenc',), 'hevc_nvenc', 'p010le')):
            p = plan('--scene','keeper','--path','film','--shutter','15','--film',look,'--pipe-p010',*flags)
            a, e = p['renderer'], p['encoder']
            self.assertEqual((p['pixel_format'],p['bytes_per_frame']),('p010le',1280*720*3))
            self.assertEqual((value(a,'--spp'),value(a,'--film')),('15',look))
            self.assertEqual((value(e,'-c:v'),value(e,'-pix_fmt'),value(e,'-pixel_format')),(codec,fmt,'p010le'))
            self.assertIn('--pipe-p010',a)
            self.assertNotIn('-vf',e)
            self.assertIn('hevc_metadata',value(e,'-bsf:v'))
        for bad in (('--film',look),('--look','classic'),('--path','film','--pipe-nv12','--pipe-p010')):
            with self.assertRaises(SystemExit):
                plan(*bad)

    def test_ink(self):
        p = plan('--scene','kite','--path','ink','--ink','hold=1,grain=0','--ink-style','ink.json','--pipe-nv12')
        a = p['renderer']
        self.assertEqual((value(a,'--scene'),value(a,'--path'),value(a,'--ink')),('kite','ink','hold=1,grain=0'))
        self.assertEqual(value(a,'--ink-style'),'ink.json')
        for k in ('--spp','--shutter','--batch','--filter','--exposure','--refit','--pose-ahead'):
            self.assertNotIn(k,a)
        self.assertEqual(plan('--input','x.forge','--path','ink','--frames','7')['source_poses'],7)
        for bad in (('--ink','hold=1'),('--path','ink','--spp','9'),('--path','ink','--shutter','3'),
                    ('--path','ink','--film','grain=0')):
            with self.assertRaises(SystemExit):
                plan(*bad)

    def test_gltf(self):
        a = plan('--gltf','a scene.glb','--camera','Close up','--path','film')['renderer']
        self.assertEqual((value(a,'--gltf'),value(a,'--camera')),('a scene.glb','Close up'))
        self.assertNotIn('--clip',a)
        for bad in (('--camera','Close up'),('--gltf','a.glb','--scene','kite')):
            with self.assertRaises(SystemExit):
                plan(*bad)

    def test_stream_stdin(self):
        p = plan('--path','film','--input','-','--width','1080','--height','1920','--pipe-nv12')
        self.assertNotIn('--pose-ahead',p['renderer'])
        self.assertEqual(value(p['renderer'],'--input'),'-')
        self.assertEqual(p['bytes_per_frame'],3110400)
        self.assertEqual(value(p['encoder'],'-video_size'),'1080x1920')

    def test_edges(self):
        for args in (('--width','1082','--pipe-nv12'), ('--stats-json','movie.mp4'),
                     ('--path','film','--tile','4'),('--path','film','--spp','2','--shutter','5')):
            with self.assertRaises(SystemExit) as exc:
                plan(*args)
            self.assertEqual(exc.exception.code, 2)
        self.assertNotIn('--pose-ahead',plan('--path','film','--frames','1')['renderer'])
        self.assertNotIn('--pipe-nv12',plan('--path','film','--width','1082')['renderer'])


if __name__ == '__main__':
    unittest.main()
