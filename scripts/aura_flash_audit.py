"""AURA Stage 2. Only flash-id and read-flash commands are permitted."""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import zlib

BASE, SIZE, SECTOR = 0xF40000, 0xC0000, 4096
SLOT = SECTOR + 320 * 480 * 2
SLOTS = (BASE, BASE + SLOT)
# SHA-256 of the 0xc00 partition table bytes in verified 805cf7de.
TABLE_SHA = '1b4d91cae89e99d0223bbf59d200c0689bdf05f8416e902df4f1dfed8cdbd5b1'


def offset(address, size):
    if (address < BASE or size <= 0 or address + size > BASE + SIZE
            or address % SECTOR or size % SECTOR):
        raise ValueError('Range outside reserved sectors or misaligned')
    return address - BASE


def digest(data):
    return hashlib.sha256(data).hexdigest()


def read_exact(path, size):
    if path.stat().st_size != size:
        raise ValueError(f'{path}: expected {size} bytes')
    data = path.read_bytes()
    if len(data) != size:
        raise ValueError('Short read')
    return data


def legacy(data, start, unknown):
    magic, length, crc, word = struct.unpack_from('<4sIII', data, start)
    if magic not in (b'ASC1', b'ASC2'):
        return None
    record = dict(address=f'0x{BASE+start:06X}', magic=magic.decode(), state='invalid',
                  payload_bytes=length)
    if magic == b'ASC2':
        check, = struct.unpack_from('<I', data, start+16)
        record['generation'] = word
        if not word or zlib.crc32(data[start:start+16]) != check:
            return record
        header = 20
    else:
        if word != (0xffffffff ^ 0x31435341 ^ length ^ crc):
            return record
        header = 16
    pos = start + SECTOR
    if not length and not crc and magic == b'ASC2':
        record['state'] = 'valid deletion marker'
    else:
        limit = SIZE-pos if start and magic == b'ASC1' else 0x18000-SECTOR
        if not 20 < length <= limit:
            return record
        blob = data[pos:pos+length]
        if zlib.crc32(blob) != crc:
            return record
        tag, w, h, fps, frames, duration, size = struct.unpack_from('<4sHHHHII', blob)
        if tag != b'AUM1':
            return record
        if (w,h,fps,frames,duration) == (320,480,0,1,0) and size == length-20 and (
                blob[20:22] == b'\xff\xd8' and blob[-2:] == b'\xff\xd9'):
            record['state'] = 'JPEG envelope and CRC valid'
        elif (start and magic == b'ASC1' and (w,h) in ((160,240),(240,360),(320,480))
              and 1 <= fps <= 10 and 1 <= duration <= 60000
              and frames == (duration*fps+999)//1000 and 16+4*frames < length):
            sizes = struct.unpack_from(f'<{frames}I', blob, 16)
            if sum(sizes)+16+4*frames != length or min(sizes)<16 or max(sizes)>0x17000:
                return record
            record['state'] = 'legacy clip envelope and CRC valid'
        else:
            return record
    # Mask only verified record bytes in a private analysis copy. Preserve slack.
    unknown[start:start+header] = b'\xff'*header
    unknown[pos:pos+length] = b'\xff'*length
    return record


def ranges(indices):
    result = []
    for i in indices:
        if result and i == result[-1][1]+1:
            result[-1][1] = i
        else:
            result.append([i,i])
    return [f'0x{BASE+a*SECTOR:06X}-0x{BASE+(b+1)*SECTOR-1:06X}' for a,b in result]


def inspect(data, expected=None):
    if len(data) != SIZE:
        raise ValueError('Only a complete 786432-byte reserved dump is accepted')
    checksum = digest(data)
    if expected is not None and checksum != expected.lower():
        raise ValueError('SHA-256 mismatch')
    unknown = bytearray(data)
    records = [r for start in (0,0x18000) if (r := legacy(data,start,unknown))]
    def sectors(buf):
        return [i for i in range(SIZE//SECTOR)
                if buf.count(b'\xff',i*SECTOR,(i+1)*SECTOR) != SECTOR]
    used = sectors(data)
    overlap = []
    for name, address in zip('AB', SLOTS):
        start = offset(address,SLOT)
        if any(start <= i*SECTOR < start+SLOT for i in used):
            overlap.append(name)
    signatures = []
    for i in sectors(unknown):
        block = unknown[i*SECTOR:(i+1)*SECTOR]
        for tag in (b'ASC1',b'ASC2',b'AUM1',b'\xff\xd8\xff'):
            loc = block.find(tag)
            if loc >= 0:
                signatures.append([f'0x{BASE+i*SECTOR+loc:06X}',tag.hex()])
    return dict(sha256=checksum, bytes=len(data), empty_sectors=192-len(used),
                empty=ranges(sorted(set(range(192))-set(used))), occupied=ranges(used),
                records=records, unknown=ranges(sectors(unknown)), possible_signatures=signatures,
                overlap=overlap, verdict='STOP: preserve existing data' if used else
                'All bytes FF in this dump only. No write authorized.')


def ports():
    # Enumerate USB serial candidates without opening or resetting any port.
    ps = r"""Get-PnpDevice -PresentOnly -Class Ports -ErrorAction SilentlyContinue |
      Where-Object { $_.InstanceId -match '^USB\\VID_(303A|10C4|1A86|0403)' } |
      ForEach-Object { if ($_.FriendlyName -match '\((COM\d+)\)') { $Matches[1] } }
      exit 0"""
    result = subprocess.run(['powershell.exe','-NoProfile','-NonInteractive','-Command',ps],
                            capture_output=True, text=True, check=True, timeout=30)
    return sorted(set(result.stdout.split()))


def choose(candidates):
    if len(candidates)!=1 or not re.fullmatch(r'COM[1-9]\d*',candidates[0], re.I):
        raise ValueError(f'Expected one USB serial candidate, got {candidates}. Specify --port COMn.')
    return candidates[0].upper()


def find_tool():
    tools = Path(os.environ.get('LOCALAPPDATA', ''))/'Arduino15/packages/esp32/tools/esptool_py'
    for path in sorted(tools.glob('5.*/esptool.exe'), reverse=True):
        return str(path)
    exe = shutil.which('esptool.exe')
    if not exe:
        raise ValueError('Supply --esptool with the path to Espressif esptool v5')
    return exe


def capture(exe, port, folder):
    port = choose([port])
    folder = folder.resolve()
    folder.mkdir(parents=True, exist_ok=False)
    base = [exe, '--chip','esp32s3','--port',port,'--baud','115200',
            '--before','no-reset','--after','no-reset']
    result = subprocess.run(base+['flash-id'], check=True, stdout=subprocess.PIPE,
                            text=True, timeout=60)
    if not re.search(r'Detected flash size:\s*16\s*MB\b',result.stdout,re.I):
        raise ValueError('16 MB flash not confirmed')
    def read(address, size, name):
        if (address,size) != (0x8000,SECTOR):
            offset(address,size)
        path = folder/name
        subprocess.run(base+['read-flash',hex(address),hex(size),str(path)], check=True,
                       stdout=sys.stderr, timeout=360)
        return read_exact(path,size)
    table = read(0x8000, SECTOR,'partition-sector.bin')
    if digest(table[:0xc00]) != TABLE_SHA:
        raise ValueError('Unrecognized partition table. Stopped before reading the reserved region.')
    first = read(BASE,SIZE,'reserved.bin')
    second = read(BASE,SIZE,'second-read.bin')
    if digest(first) != digest(second) or first != second:
        raise ValueError('Independent reads differ. Both retained, neither verified.')
    report = inspect(read_exact(folder/'reserved.bin',SIZE),digest(second))
    report.update(port=port, partition_table_sha256=TABLE_SHA, verified_reads=2)
    (folder/'SHA256SUMS.txt').write_text(''.join(
        f'{digest((folder/name).read_bytes())}  {name}\n'
        for name in ['reserved.bin','second-read.bin','partition-sector.bin']),encoding='ascii')
    (folder/'verified.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='action',required=True)
    commands.add_parser('ports')
    backup = commands.add_parser('backup')
    backup.add_argument('--port')
    backup.add_argument('--esptool', type=Path)
    backup.add_argument('--out', type=Path)
    offline = commands.add_parser('inspect')
    offline.add_argument('file',type=Path)
    offline.add_argument('--sha256')
    args = parser.parse_args()
    if args.action == 'ports':
        print('USB serial candidates:', ports())
        return 0
    if args.action == 'backup':
        folder = args.out or Path('AURA-backup-'+datetime.datetime.now().strftime('%Y%m%d-%H%M%S'))
        print('New backup directory:',folder.resolve(),file=sys.stderr)
        report = capture(str(args.esptool.resolve()) if args.esptool else find_tool(),
                         args.port or choose(ports()),folder)
    else:
        report = inspect(read_exact(args.file,SIZE),args.sha256)
    print(json.dumps(report,indent=2))
    return 2 if report['occupied'] else 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError,OSError,subprocess.SubprocessError) as error:
        sys.exit(f'STOP: {error}')
