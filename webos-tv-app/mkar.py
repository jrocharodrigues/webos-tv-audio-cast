import os
members = ['debian-binary', 'control.tar.gz', 'data.tar.gz']
open('/tmp/pkg/debian-binary', 'w').write('2.0\n')

def entry(name, data):
    hdr = name.ljust(16)[:16] + '1795560088'.ljust(12) + '0'.ljust(6) + '0'.ljust(6) \
        + '100644'.ljust(8) + str(len(data)).ljust(10) + '`\n'
    return hdr.encode() + data + (b'\n' if len(data) % 2 else b'')

out = b'!<arch>\n'
for m in members:
    with open('/tmp/pkg/' + m, 'rb') as f:
        out += entry(m, f.read())
open('/tmp/pkg/webostvcast.ipk', 'wb').write(out)
print('on-tv ipk built:', os.path.getsize('/tmp/pkg/webostvcast.ipk'))
