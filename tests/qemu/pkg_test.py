"""Exercise a static creg repository containing the hello and libgreeting examples."""
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import sys
import threading
from qemu_test import Ciel


class Handler(SimpleHTTPRequestHandler):
    def do_GET(self):
        self.server.requests.append(self.path)
        if self.path.endswith(self.server.corrupt):
            self.send_response(200)
            self.send_header('Content-Length', '6')
            self.end_headers()
            self.wfile.write(b'broken')
        else:
            super().do_GET()


def run(iso, repo):
    key = json.loads((repo/'index.json').read_text())['public_key']
    server = ThreadingHTTPServer(('127.0.0.1', 0), partial(Handler, directory=str(repo)))
    server.requests, server.corrupt = [], '.none'
    threading.Thread(target=server.serve_forever, daemon=True).start()
    vm = Ciel(iso, mem=8, qmp_port=4467, verbose=False)

    def command(line, status=0):
        start = len(vm.serial())
        vm.line(line)
        assert vm.wait_for_serial('ring 3 exit status ', 12, start), vm.serial()[-700:]
        log = vm.serial()[start:]
        assert f'ring 3 exit status {status}\n' in log, log
        return log

    try:
        vm.start(extra=['-netdev','user,id=lan','-device','e1000,netdev=lan,id=nic'])
        vm.select_boot_mode('text')
        assert vm.wait_for_serial('text console ready', 15)
        url = f'http://10.0.2.2:{server.server_port}'
        command(f'pkg repo {url} {"0"*64}')
        command('pkg update', 1)
        command(f'pkg repo {url} {key}')
        command('pkg update')
        command(f'pkg repo {url}/other')
        command('pkg search', 1)
        command(f'pkg repo {url}')
        assert key in command('pkg repo')
        assert 'libgreeting' in command('pkg search')
        server.corrupt = '.idx'
        command('pkg update', 1)
        before = len(server.requests)
        assert 'libgreeting' in command('pkg category development')
        assert 'libgreeting.so.1' in command('pkg info libgreeting')
        assert len(server.requests) == before
        server.corrupt = '.cpkg'
        command('pkg install hello', 1)
        assert 'libgreeting' not in command('pkg list')
        server.corrupt = '.none'
        command('pkg install hello')
        assert 'libgreeting' in command('pkg list')
        command('pkg verify')
        command('hello')
        command('pkg remove libgreeting', 1)
        command('pkg remove hello')
        command('pkg autoremove')
        assert 'libgreeting' not in command('pkg list')
        print('Signed registry, cached lookup, automatic library, launch and removal (8 MiB): OK')
    finally:
        vm.stop()
        vm.cleanup()
        server.shutdown()
        server.server_close()


if __name__ == '__main__':
    run(sys.argv[1], Path(sys.argv[2]).resolve())
