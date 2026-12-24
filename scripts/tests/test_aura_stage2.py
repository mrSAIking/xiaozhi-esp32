import hashlib
import importlib.util
from pathlib import Path
import shutil
import struct
import tempfile
import unittest
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / 'main/boards/anime-companion-s3'
spec = importlib.util.spec_from_file_location('audit', ROOT / 'scripts/aura_flash_audit.py')
audit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audit)
EMPTY = b'\xff' * 0xc0000


class Reserved(unittest.TestCase):
    def test_bounds(self):
        self.assertEqual(audit.BASE, 0xf40000)
        self.assertEqual(audit.BASE + audit.SIZE, 0x1000000)
        self.assertEqual(audit.SLOTS, (0xf40000, 0xf8c000))
        self.assertEqual(audit.SLOT, 0x4c000)
        for start, size in [(0xf3ffff, 1), (0xf40001, 4096), (0xffffff, 2),
                            (0xf40000, 0), (0xf40000, -4096), (0xf40000, 4095)]:
            with self.assertRaises(ValueError):
                audit.offset(start, size)
        self.assertEqual(audit.offset(0xfff000, 4096), 0xbf000)

    def test_empty(self):
        result = audit.inspect(EMPTY)
        self.assertEqual(result['empty_sectors'], 192)
        self.assertEqual(result['occupied'], [])
        self.assertFalse(result['overlap'])
        self.assertEqual(result['sha256'], hashlib.sha256(EMPTY).hexdigest())

    def test_unknown_and_overlap(self):
        for i, expected in [(0, ['A']), (0x4bfff, ['A']), (0x4c000, ['B']),
                            (0x97fff, ['B']), (0x98000, []), (-1, [])]:
            data = bytearray(EMPTY)
            data[i] = 0
            result = audit.inspect(data)
            self.assertEqual(result['overlap'], expected)
            self.assertTrue(result['unknown'])
            self.assertEqual(result['empty_sectors'], 191)

    def test_legacy(self):
        jpeg = b'\xff\xd8' + bytes(40) + b'\xff\xd9'
        blob = struct.pack('<4sHHHHII', b'AUM1', 320, 480, 0, 1, 0, len(jpeg)) + jpeg
        crc = zlib.crc32(blob)
        for start, fmt in [(0,b'ASC1'), (0,b'ASC2'), (0x18000,b'ASC2')]:
            data = bytearray(EMPTY)
            header = struct.pack('<4sII', fmt, len(blob), crc)
            if fmt == b'ASC2':
                header += struct.pack('<I', 11)
                check = zlib.crc32(header)
            else:
                check = 0xffffffff ^ int.from_bytes(fmt,'little') ^ len(blob) ^ crc
            data[start:start+len(header)+4] = header + struct.pack('<I', check)
            data[start+4096:start+4096+len(blob)] = blob
            result = audit.inspect(data)
            self.assertEqual(result['records'][0]['state'], 'JPEG envelope and CRC valid')
            self.assertEqual(result['overlap'], ['A'])
            self.assertFalse(result['unknown'])
            for bad in [start+len(header), start+4096+30]:
                corrupt = data.copy()
                corrupt[bad] ^= 1
                self.assertEqual(audit.inspect(corrupt)['records'][0]['state'], 'invalid')
                self.assertTrue(audit.inspect(corrupt)['unknown'])
            data[start+300] = 1
            self.assertTrue(audit.inspect(data)['unknown'])

    def test_bad_dump(self):
        for data in [b'', EMPTY[:-1], EMPTY+b'x']:
            with self.assertRaises(ValueError):
                audit.inspect(data)
        with self.assertRaises(ValueError):
            audit.inspect(EMPTY, '0'*64)

    def test_port_selection(self):
        self.assertEqual(audit.choose(['COM8']), 'COM8')
        for candidates in [[], ['COM3','COM7'], ['--erase']]:
            with self.assertRaises(ValueError):
                audit.choose(candidates)

    def test_double_read(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            calls = []
            def fake(cmd, **kwargs):
                calls.append(cmd)
                self.assertIn('--after', cmd)
                if cmd[-1] == 'flash-id':
                    return type('Result', (), {'stdout':'Detected flash size: 16MB\n'})
                self.assertEqual(cmd[-4], 'read-flash')
                start, size = [int(x,0) for x in cmd[-3:-1]]
                self.assertIn((start,size), [(0x8000,4096),(0xf40000,len(EMPTY))])
                Path(cmd[-1]).write_bytes(EMPTY[:size])
            with patch.object(audit.subprocess, 'run', fake):
                with self.assertRaises(ValueError):
                    audit.capture('tool', 'COM8', root/'bad')
                self.assertEqual(len(calls),2)
                with patch.object(audit,'TABLE_SHA',hashlib.sha256(EMPTY[:3072]).hexdigest()):
                    a = audit.capture('tool', 'COM8', root/'ok')
                    self.assertEqual(a['empty_sectors'],192)
                    with self.assertRaises(FileExistsError):
                        audit.capture('tool','COM8',root/'ok')
                    self.assertEqual(len(calls),6)
                    def mismatch(cmd, **kwargs):
                        r = fake(cmd, **kwargs)
                        if len(calls)==10:
                            Path(cmd[-1]).write_bytes(b'X'+EMPTY[1:])
                        return r
                    with patch.object(audit.subprocess,'run',mismatch):
                        with self.assertRaises(ValueError):
                            audit.capture('tool','COM8',root/'mismatch')
                    self.assertFalse((root/'mismatch'/'verified.json').exists())


class Boot(unittest.TestCase):
    def test_boot_separation(self):
        header = (BOARD/'aura_boot_metrics.h').read_text()
        for forbidden in ['esp_partition', 'nvs_', 'crc32', 'xTaskCreate', 'malloc(',
                          'vTaskDelay', 'wallpaper', 'esp_restart']:
            self.assertNotIn(forbidden,header)
        for token in ['esp_reset_reason()', 'MALLOC_CAP_INTERNAL', 'MALLOC_CAP_SPIRAM',
                      'minimum_free_bytes','largest_free_block','uxTaskGetStackHighWaterMark']:
            self.assertIn(token,header)
        self.assertIn('aura::boot::Reset()', (ROOT/'main/main.cc').read_text())
        app = (ROOT/'main/application.cc').read_text()
        for stage in ['display ready','audio started','Wi-Fi connected','activation done','first standby']:
            self.assertIn(stage,app)

    @unittest.skipUnless(shutil.which('c++') or shutil.which('cl'), 'C++ compiler required')
    def test_log_format(self):
        from test_aura_transitions import build_and_run
        header = (BOARD/'aura_boot_metrics.h').read_text()
        code = r'''
#include <cstdio>
#include <cassert>
#include <cstring>
char line[512];
#define ESP_LOGI(tag, ...) std::snprintf(line,sizeof(line),__VA_ARGS__)
struct Board { static const char* ResetReasonName(int){return "brownout";} };
int esp_reset_reason(){return 9;}
enum {MALLOC_CAP_INTERNAL=1,MALLOC_CAP_8BIT=2,MALLOC_CAP_SPIRAM=4};
struct multi_heap_info_t {size_t total_free_bytes,largest_free_block,minimum_free_bytes;};
void heap_caps_get_info(multi_heap_info_t* h,int caps){assert(caps==3); *h={555,333,111};}
size_t heap_caps_get_free_size(int cap){assert(cap==4);return 999;}
unsigned uxTaskGetStackHighWaterMark(void*){return 444;}
'''
        code += '\n'.join(l for l in header.splitlines() if not l.startswith('#'))
        code += r'''
int main(){
    aura::boot::Reset();
    assert(strstr(line,"brownout") && strstr(line,"9"));
    aura::boot::Metrics("ready");
    assert(!strcmp(line,"ready internal free=555 largest=333 min=111 PSRAM free=999 stack HWM=444 B"));
}
'''
        build_and_run(code)
