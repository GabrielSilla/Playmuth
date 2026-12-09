import pathlib
root = pathlib.Path(__file__).parent
data = (root / 'dashboard.html').read_bytes()
(root / 'dashboard_html.h').write_text(
    '/* Generated from dashboard.html */\nstatic const unsigned char dashboard_html[] = {\n' +
    ',\n'.join(','.join(str(b) for b in data[i:i+24]) for i in range(0, len(data), 24)) +
    '\n};\n', encoding='ascii')
