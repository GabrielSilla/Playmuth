"""Exercise the payload's HTTP code with completed, partial and hostile inputs."""
import json
import hashlib
import pathlib
import os
import socket
import subprocess
import struct
import sys
import tempfile
import time
import urllib.error
import urllib.request

with tempfile.TemporaryDirectory() as tmp:
    root = pathlib.Path(tmp)
    snapshot = 'PPSA12345-1800000000-123'
    folder = root / snapshot
    folder.mkdir()
    (folder / 'manifest.txt').write_text('TRIGGER PPSA12345\nFILES 1\nBYTES 42\nRESULT COPIED_AND_BYTE_VERIFIED\n')
    (folder / 'files.tsv').write_text('42\t/user/home/123/save<"&>.bin\n')
    (root / (snapshot + '.partial')).mkdir()
    (root / 'FAKE78002-1800000000-123').symlink_to('/etc', target_is_directory=True)
    # Actual SFO layout: TITLE as a UTF-8 string in a bounded binary table.
    meta = folder / 'source-0003' / 'user' / 'PPSA12345'
    meta.mkdir(parents=True)
    title = 'Jogo de ação <Teste>'.encode() + b'\0'
    sfo = struct.pack('<4sIIII', b'\0PSF', 0x101, 36, 44, 1)
    sfo += struct.pack('<HHIII', 0, 0x204, len(title), len(title), 0)
    sfo += b'TITLE\0\0\0' + title
    (meta / 'save.sfo').write_bytes(sfo)
    if '--preview' in sys.argv:
        port = 9088
    else:
        with socket.socket() as available:
            available.bind(('127.0.0.1', 0))
            port = available.getsockname()[1]
    environment = dict(os.environ, BKP_TEST_PORT=str(port))
    process = subprocess.Popen([sys.argv[1], tmp], env=environment)
    base = f'http://127.0.0.1:{port}'
    def get(path):
        with urllib.request.urlopen(base + path, timeout=4) as response:
            return response.read()
    def post(path, token=None):
        headers = {'X-Save-BKP-Token': token} if token else {}
        request = urllib.request.Request(base + path, data=b'', headers=headers, method='POST')
        with urllib.request.urlopen(request, timeout=8) as response:
            return json.loads(response.read())
    try:
        for _ in range(50):
            if process.poll() is not None:
                raise AssertionError('HTTP fixture failed to start')
            try:
                page = get('/')
                break
            except OSError:
                time.sleep(.05)
        else:
            raise AssertionError('HTTP fixture did not start')
        assert b'Save-BKP' in page and b'innerHTML' not in page
        assert json.loads(get('/api/status'))['usb'] is True
        ids = json.loads(get('/api/backups'))
        assert set(ids) == {snapshot, snapshot + '.partial'}
        detail = json.loads(get('/api/detail?id=' + snapshot))
        assert 'COPIED_AND_BYTE_VERIFIED' in detail['manifest']
        assert 'save<"&>.bin' in detail['files']
        catalog = json.loads(get('/api/catalog'))
        assert catalog == [{'id': snapshot, 'title': 'PPSA12345', 'files': 1, 'bytes': 42, 'timestamp': 1800000000}]
        assert json.loads(get('/api/titles')) == {'PPSA12345': 'Jogo de ação <Teste>'}
        # Prefer installed metadata, decoding JSON escapes rather than displaying them.
        param = root / 'PPSA12345.param.json'
        param.write_text(json.dumps({'localizedParameters': {'en-US': {'titleName': 'Ação "Especial" 🎮'}}}))
        assert json.loads(get('/api/titles'))['PPSA12345'] == 'Ação "Especial" 🎮'
        param.unlink()
        (meta / 'save.sfo').write_bytes(sfo[:30])
        assert json.loads(get('/api/titles')) == {}
        # Homebrew restore goes through the actual HTTP route and filesystem engine.
        home_id = 'FAKE78002-1800000001-123'
        home = root / home_id
        home.mkdir()
        (home / 'manifest.txt').write_text('TRIGGER FAKE78002\nSOURCE source-0001 /data/PC/FH2/saves\nRESULT COPIED_AND_BYTE_VERIFIED\n')
        source = home / 'source-0001'
        source.mkdir()
        (source / 'progress.bin').write_bytes(b'progress from USB')
        local = root / 'console/data/PC/FH2/saves'
        local.mkdir(parents=True)
        (local / 'progress.bin').write_bytes(b'current progress')
        current_user = root / 'console/user/home/abcdef12'
        current_user.mkdir(parents=True)
        (current_user / 'username.dat').write_text('Jogador local')
        info = json.loads(get('/api/restore-info?id=' + home_id))
        assert info['sources'] == ['homebrew']
        assert info['users'] == [{'id': 'abcdef12', 'name': 'Jogador local'}]
        token = info['token']
        assert len(token) == 32
        assert post('/api/pause?value=1', token)['ok']
        assert json.loads(get('/api/status'))['paused'] is True
        assert post('/api/pause?value=0', token)['ok']
        assert json.loads(get('/api/status'))['paused'] is False
        restore_url = '/api/restore?id=' + home_id + '&source=homebrew&target=none'
        for supplied in [None, 'incorrect']:
            try:
                post(restore_url, supplied)
                raise AssertionError('Restore without a valid token was accepted')
            except urllib.error.HTTPError as error:
                assert error.code == 403
        try:
            get(restore_url)
            raise AssertionError('A GET changed save files')
        except urllib.error.HTTPError as error:
            assert error.code == 403
        digest = hashlib.sha256((source / 'progress.bin').read_bytes()).hexdigest()
        (root / 'busy').touch()
        result = post(restore_url, token)
        assert not result['ok'] and result['completed'] == 0
        assert (local / 'progress.bin').read_bytes() == b'current progress'
        (root / 'busy').unlink()
        result = post(restore_url, token)
        assert result['ok'] and result['completed'] == 1 and result['usbPreserved']
        assert (local / 'progress.bin').read_bytes() == b'progress from USB'
        assert hashlib.sha256((source / 'progress.bin').read_bytes()).hexdigest() == digest
        recovery = list((root / 'console/data/save-bkp/restore-recovery').glob('*/item-000/previous/progress.bin'))
        assert len(recovery) == 1 and recovery[0].read_bytes() == b'current progress'
        # Invalid origins cannot turn a USB manifest into an arbitrary write primitive.
        (home / 'manifest.txt').write_text('TRIGGER FAKE78002\nSOURCE source-0001 /data/unauthorized\nRESULT COPIED_AND_BYTE_VERIFIED\n')
        result = post(restore_url, token)
        assert not result['ok'] and result['completed'] == 0
        assert not (root / 'console/data/unauthorized').exists()
        # For native saves, no fresh destination means no writes to live save files.
        (folder / 'manifest.txt').write_text('TRIGGER PPSA12345\nSOURCE source-0002 /user/home/1bc1781d/savedata_prospero\nRESULT COPIED_AND_BYTE_VERIFIED\n')
        native = folder / 'source-0002/PPSA12345'
        native.mkdir(parents=True)
        (native / 'sdimg_slot1').write_bytes(b'encrypted fixture')
        result = post('/api/restore?id=' + snapshot + '&source=1bc1781d&target=abcdef12', token)
        assert not result['ok'] and 'abra este jogo' in result['error']
        assert result['code'] == 'LOCAL_SAVE_REQUIRED' and result['missingFile'] == 'sdimg_slot1'
        assert not (current_user / 'savedata_prospero').exists()
        # Missing one slot also blocks the whole plan before any installation.
        destination = current_user / 'savedata_prospero/PPSA12345'
        destination.mkdir(parents=True)
        (destination / 'sdimg_slot1').write_bytes(b'local template')
        (native / 'sdimg_GameSaveData0').write_bytes(b'backup progress')
        result = post('/api/restore?id=' + snapshot + '&source=1bc1781d&target=abcdef12', token)
        assert not result['ok'] and result['completed'] == 0
        assert result['code'] == 'LOCAL_SAVE_REQUIRED' and result['missingFile'] == 'sdimg_GameSaveData0'
        assert (destination / 'sdimg_slot1').read_bytes() == b'local template'
        # Exercise copying native payload files without overwriting target identity.
        mounted_source, mounted_target = root / 'mounted-source', root / 'mounted-target'
        for mount in [mounted_source, mounted_target]:
            (mount / 'sce_sys').mkdir(parents=True)
        (mounted_source / 'sce_sys/param.sfo').write_bytes(b'old user identity')
        (mounted_target / 'sce_sys/param.sfo').write_bytes(b'new user identity')
        (mounted_source / 'slot.bin').write_bytes(b'old progress')
        (mounted_target / 'slot.bin').write_bytes(b'new progress')
        (mounted_target / 'stale.bin').write_bytes(b'extra current data')
        subprocess.run([sys.argv[1], '--game-files', str(mounted_source), str(mounted_target)], check=True)
        assert (mounted_target / 'slot.bin').read_bytes() == b'old progress'
        assert (mounted_target / 'sce_sys/param.sfo').read_bytes() == b'new user identity'
        assert (mounted_source / 'sce_sys/param.sfo').read_bytes() == b'old user identity'
        assert not (mounted_target / 'stale.bin').exists()
        # Oversized offsets and absent terminators must never be trusted.
        bad = bytearray(sfo)
        bad[12:16] = struct.pack('<I', 0xffffffff)
        (meta / 'save.sfo').write_bytes(bad)
        assert json.loads(get('/api/titles')) == {}
        for path in ['/api/detail?id=../../etc', '/api/detail?id=%2e%2e%2fetc',
                     '/api/detail?id=FAKE78002-1800000000-123', '/etc/passwd']:
            try:
                get(path)
                raise AssertionError('Unexpected access: ' + path)
            except urllib.error.HTTPError as error:
                assert error.code == 404
        # Browser/network packets may split the request line and headers.
        with socket.create_connection(('127.0.0.1', port), timeout=4) as client:
            client.sendall(b'GET /api/sta')
            time.sleep(.05)
            client.sendall(b'tus HTTP/1.1\r\nHost: localhost\r\n\r\n')
            response = b''
            while True:
                data = client.recv(4096)
                if not data:
                    break
                response += data
            assert response.startswith(b'HTTP/1.1 200')
        with socket.create_connection(('127.0.0.1', port), timeout=4) as client:
            client.sendall(b'POST / HTTP/1.1\r\nHost: localhost\r\n\r\n')
            assert client.recv(4096).startswith(b'HTTP/1.1 400')
        print('HTTP and restore checks passed: catalog, metadata, malformed SFO, access boundaries, tokens, USB preservation, homebrew restore, recovery copy, native preflight and destination identity.')
        if '--preview' in sys.argv:
            (home / 'manifest.txt').write_text('TRIGGER FAKE78002\nSOURCE source-0001 /data/PC/FH2/saves\nFILES 1\nBYTES 17\nRESULT COPIED_AND_BYTE_VERIFIED\n')
            param.write_text(json.dumps({'localizedParameters': {'pt-BR': {'titleName': 'Jogo de ação · exemplo'}}}))
            print('Preview fixture: http://127.0.0.1:9088', flush=True)
            process.wait()
    finally:
        process.terminate()
        process.wait(timeout=5)
