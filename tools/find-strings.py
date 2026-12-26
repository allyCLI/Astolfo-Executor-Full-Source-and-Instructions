import re, os

base = os.path.expandvars(r'%LOCALAPPDATA%\Bloxstrap\Versions\version-70bb79661b974de9')
files = ['RobloxPlayerBeta.dll', 'RobloxPlayerBeta.dll.emulator-cur', 'RobloxPlayerBeta.exe']
for name in files:
    p = os.path.join(base, name)
    if not os.path.exists(p):
        print('missing', name)
        continue
    data = open(p, 'rb').read()
    print('=====', name, len(data))
    found_any = False
    for needle in [b'Cannot construct player information', b'RbxTransport token or port is empty']:
        idx = data.find(needle)
        print(' ', needle.decode(), '->', hex(idx) if idx >= 0 else 'not found')
        if idx >= 0:
            found_any = True
            s = max(0, idx - 400)
            e = min(len(data), idx + 400)
            for r in re.findall(rb'[ -~]{6,}', data[s:e])[:24]:
                print('      ', r.decode('ascii', 'replace'))
    if not found_any:
        print('  (none of the strings)')
