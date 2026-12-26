import os
p = os.path.expandvars(r'%LOCALAPPDATA%\Bloxstrap\Versions\version-70bb79661b974de9\RobloxPlayerBeta.exe')
data = open(p, 'rb').read()
names = [
    b'ClientRakNetDisabledWhenRbxTransportEnabled',
    b'DFFlagClientRakNetDisabledWhenRbxTransportEnabled',
    b'FFlagClientRakNetDisabledWhenRbxTransportEnabled',
    b'DFFlagRakNetDisabled',
    b'FFlagRakNetDisabled',
    b'DFFlagRbxTransportDisabled',
    b'FFlagRbxTransportDisabled',
    b'DFFlagRakNetFallbackToRbxTransport',
]
for n in names:
    print(n.decode(), data.find(n))
