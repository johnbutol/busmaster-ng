"""Writes InstrumentsDemo.bminst, the demo instrument for InstrumentsDemo.dbc (python make_demo.py).

The signals are found by the name BUSMASTER gives the database: the name of the converted file without its dot,
"InstrumentsDemodbf", on CAN channel 1 (CHANNEL0).
"""
import base64
import os
import struct
import zlib
from xml.sax.saxutils import quoteattr

DB = 'SIGNAL:CAN:CHANNEL0:InstrumentsDemodbf:'


def control(kind, name, x, y, w, h, **props):
    props = dict(Name=name, Left=x, Top=y, Width=w, Height=h, **props)
    lines = ['  <Control Type="%s">' % kind]
    for key, value in props.items():
        if isinstance(value, bool):
            value = 'true' if value else 'false'
        lines.append('    <Property Name=%s Value=%s/>' % (quoteattr(key), quoteattr(str(value))))
    lines.append('  </Control>')
    return '\n'.join(lines)


def png(size, color_at):
    """A PNG of size x size pixels, RGBA: color_at(x, y) gives (r, g, b, a) at a point (4 x 4 samples a pixel)."""
    rows = b''
    for y in range(size):
        row = bytearray([0])
        for x in range(size):
            total = [0, 0, 0, 0]
            for sy in range(4):
                for sx in range(4):
                    c = color_at(x + (sx + 0.5) / 4, y + (sy + 0.5) / 4)
                    if c:
                        for i in range(3):
                            total[i] += c[i] * c[3]
                        total[3] += c[3]
            alpha = total[3] / 16
            row += bytes([round(total[i] / total[3]) if total[3] else 0 for i in range(3)] + [round(alpha)])
        rows += bytes(row)

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    data = (bytes([0x89]) + b'PNG' + bytes([13, 10, 26, 10])
            + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))
    return base64.b64encode(data).decode('ascii')


def warning(fill):
    """a warning triangle with an exclamation mark"""
    def at(x, y):
        def side(ax, ay, bx, by):
            return (bx - ax) * (y - ay) - (by - ay) * (x - ax)
        inside = side(24, 3, 46, 43) >= 0 and side(46, 43, 2, 43) >= 0 and side(2, 43, 24, 3) >= 0
        if not inside:
            return None
        if (22 <= x <= 26 and 16 <= y <= 32) or (x - 24) ** 2 + (y - 37.5) ** 2 <= 2.8 ** 2:
            return (32, 32, 32, 255)
        return fill + (255,)
    return png(48, at)


def head_light(x, y):
    """the symbol of the head lights: a lamp and its beams"""
    green = (0, 170, 60, 255)
    if x >= 22 and (x - 22) ** 2 + (y - 24) ** 2 <= 15 ** 2:
        return green
    if 19 <= x < 22 and 9 <= y <= 39:
        return green
    for beam in (12, 20, 28, 36):
        if 2 <= x <= 15 and abs(y - (beam + (15 - x) * 0.25)) <= 1.6:
            return green
    return None


controls = [
    control('GroupBox', 'Dashboard', 8, 8, 424, 364, Text='Dashboard (received)'),
    control('GroupBox', 'Commands', 440, 8, 232, 364, Text='Commands (sent)'),
    control('AnalogGauge', 'Speed', 18, 30, 200, 200, Text='Speed', Variable=DB + 'EngineData:VehicleSpeed',
            Minimum=0, Maximum=250, MajorStep=50, MinorTicks=4, LowerRange=130, UpperRange=200),
    control('AnalogGauge', 'Rpm', 222, 30, 200, 200, Text='Engine', Variable=DB + 'EngineData:EngineSpeed',
            Minimum=0, Maximum=8000, MajorStep=1000, MinorTicks=1, LowerRange=5000, UpperRange=6500),
    control('Label', 'Coolant', 24, 240, 190, 22, Text='Coolant', Variable=DB + 'EngineData:CoolantTemp',
            Decimals=0),
    control('Label', 'ThrottleShown', 228, 240, 190, 22, Text='Throttle', Variable=DB + 'EngineData:Throttle',
            Decimals=1),
    control('Led', 'HeadLightLed', 24, 280, 130, 26, Text='Head light', Variable=DB + 'Lights:HeadLight',
            OnColor='#FFD800', OffColor='#505040'),
    control('Led', 'HazardLed', 160, 280, 130, 26, Text='Hazard', Variable=DB + 'Lights:Hazard',
            OnColor='#FF8000', OffColor='#504030'),
    control('Led', 'EngineLed', 296, 280, 130, 26, Text='Engine on', Variable=DB + 'Control:EngineOn'),
    control('Button', 'EngineButton', 456, 34, 200, 32, Text='Engine on / off', Variable=DB + 'Control:EngineOn',
            Mode='Toggle', PressedValue=1, ReleasedValue=0),
    control('Label', 'TargetLabel', 456, 78, 200, 20, Text='Target speed'),
    control('TrackBar', 'TargetSpeed', 452, 98, 208, 48, Variable=DB + 'Control:TargetSpeed', Minimum=0,
            Maximum=250, Step=5, TickStep=50),
    control('Label', 'RpmLabel', 456, 156, 110, 22, Text='Engine speed'),
    control('TextBox', 'RpmBox', 566, 156, 90, 24, Variable=DB + 'EngineData:EngineSpeed', Decimals=0),
    control('Label', 'ThrottleLabel', 456, 190, 110, 22, Text='Throttle (%)'),
    control('NumericUpDown', 'Throttle', 566, 190, 90, 24, Variable=DB + 'EngineData:Throttle', Minimum=0,
            Maximum=100, Step=5),
    control('CheckBox', 'HeadLight', 456, 228, 200, 24, Text='Head light', Variable=DB + 'Lights:HeadLight'),
    control('CheckBox', 'Hazard', 456, 256, 200, 24, Text='Hazard', Variable=DB + 'Lights:Hazard'),
    control('Button', 'Horn', 456, 288, 200, 28, Text='Hazard while held', Variable=DB + 'Lights:Hazard',
            Mode='Momentary', PressedValue=1, ReleasedValue=0),
    # pictures chosen by a signal: grey or orange triangle, the head light symbol only while it is on
    control('Picture', 'HazardPicture', 24, 316, 44, 44, Image=warning((255, 140, 0)), OffImage=warning((150, 150, 150)),
            Variable=DB + 'Lights:Hazard'),
    control('Picture', 'HeadLightPicture', 80, 316, 44, 44, Image=png(48, head_light), Variable=DB + 'Lights:HeadLight'),
    control('Label', 'PicturesLabel', 136, 328, 280, 20, Text='Pictures chosen by Hazard and Head light'),
]

text = '\n'.join([
    '<?xml version="1.0" encoding="UTF-8"?>',
    '<BusmasterInstrument version="1">',
    '  <Panel Title="Instruments demo" Width="680" Height="380" BackColor="#F0F0F0"/>',
] + controls + ['</BusmasterInstrument>', ''])
path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'InstrumentsDemo.bminst')
with open(path, 'w', encoding='utf-8', newline='\n') as handle:
    handle.write(text)
print('written', path)
