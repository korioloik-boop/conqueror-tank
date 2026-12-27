"""Host tests for the compiled device network manager; no radio or board is contacted."""
import json
import os
from pathlib import Path
import secrets
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SKETCH = ROOT / 'esp32-cam-sta'
FAKES = ROOT / 'tests' / 'wifi_fakes'

class NetworkTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.work.cleanup)
        cls.folder = Path(cls.work.name)
        # Isolate test input: NEVER read a developer's real secrets.h.
        for f in ('net.cpp', 'net.h', 'wifi_settings.h', 'wifi_form.h', 'config.h', 'board_profile.h'):
            shutil.copyfile(SKETCH/f, cls.folder/f)
        cls.key = secrets.token_hex(16)
        cfg = {'STA_SSID':'', 'STA_PASS':'', 'AP_SSID':'bootstrap', 'AP_PASS':cls.key,
               'ACCESS_TOKEN':secrets.token_hex(16)}
        (cls.folder/'secrets.h').write_text(''.join(f'#define {k} {json.dumps(v)}\n' for k,v in cfg.items()))
        cls.binary = cls.folder / ('network.exe' if os.name == 'nt' else 'network')
        subprocess.run([os.environ.get('CXX') or 'c++','-std=c++11','-Wall','-Wextra','-Werror',
                        *(['-D_CRT_SECURE_NO_WARNINGS'] if os.name == 'nt' else []),
                        '-DCONFIG_IDF_TARGET_ESP32S3','-I',str(cls.folder),'-I',str(FAKES),
                        str(cls.folder/'net.cpp'),str(ROOT/'tests/wifi_behavior.cpp'),'-o',str(cls.binary)],check=True)
    def setUp(self):
        self.nvs = self.folder/self._testMethodName
    def step(self, action):
        subprocess.run([str(self.binary),action],check=True,
                       env={**os.environ,'MOCK_WIFI_NVS':str(self.nvs),'WIFI_TEST_KEY':self.key})
    def test_persistence_failure_reconnect_ap_only_physical_reset(self):
        for action in ['save','reboot','clear','default']: self.step(action)
    def test_corrupt_storage_falls_back_to_private_defaults(self):
        for blob in [b'bad', bytes(195), bytes([1])+b'X'*194]:
            self.nvs.write_bytes(blob); self.step('default')
    def test_manager_reset_operation(self):
        self.step('webreset'); self.step('default')
    def test_bounded_form_and_timing(self):
        self.step('form')

    def test_phone_page_forms_and_offline_status(self):
        subprocess.run(['node', str(ROOT/'tests/wifi_page.js')], check=True)
