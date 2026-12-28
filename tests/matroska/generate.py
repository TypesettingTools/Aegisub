#!/usr/bin/env python3
"""Regenerate the files used by the Matroska tests."""

import pathlib
import struct
import zlib

directory = pathlib.Path(__file__).parent


def element(element_id, payload):
    length = len(payload)
    size_length = next(n for n in range(1, 9) if length < (1 << (7 * n)) - 1)
    encoded = (length | (1 << (7 * size_length))).to_bytes(size_length, 'big')
    return bytes.fromhex(element_id) + encoded + payload


def uint_element(element_id, value):
    size = max(1, (value.bit_length() + 7) // 8)
    return element(element_id, value.to_bytes(size, 'big'))


# As written by live muxers
def unknown_size(element_id, payload):
    return bytes.fromhex(element_id) + b'\x01' + b'\xff' * 7 + payload


def track(number, track_type, codec, extra=b''):
    return element(
        'ae',
        uint_element('d7', number)
        + uint_element('73c5', number)
        + uint_element('83', track_type)
        + element('86', codec)
        + extra,
    )


def tracks(*entries):
    return element('1654ae6b', b''.join(entries))


def block(track_number, time, data):
    return element('a3', struct.pack('>BhB', 0x80 | track_number, time, 0x80) + data)


def cluster(time, *blocks):
    return element('1f43b675', uint_element('e7', time) + b''.join(blocks))


def write(name, *segment, before_segment=b'', cut_off=0):
    data = header + before_segment + element('18538067', b''.join(segment))
    (directory / name).write_bytes(data[: len(data) - cut_off])


header = element(
    '1a45dfa3',
    uint_element('4286', 1)
    + uint_element('42f7', 1)
    + uint_element('42f2', 4)
    + uint_element('42f3', 8)
    + element('4282', b'matroska')
    + uint_element('4287', 4)
    + uint_element('4285', 2),
)
info = element('1549a966', uint_element('2ad7b1', 1000000))
half_scale = uint_element('2ad7b1', 500000)
void = element('ec', bytes(6))
crc = element('bf', bytes(4))
subtitle = track(1, 17, b'S_TEXT/UTF8')

# A track inside another track, which libebml moves to the parent
nested = element('ae', uint_element('d7', 2) + subtitle)
write('nested-track.mkv', info, tracks(nested, void), cluster(0, block(1, 0, b'one')))

# A block with 256 laced frames
laced = element('a3', b'\x81\x00\x00\x84\xff' + b'x' * 256)
write('laced.mkv', info, tracks(subtitle), cluster(0, laced, block(1, 1, b'one')))

# Clusters of unknown size, with damaged data after the second
live = [
    unknown_size('1f43b675', uint_element('e7', time) + block(1, 0, text))
    for time, text in ((0, b'one'), (10, b'two'))
]
damaged = [info, tracks(subtitle), *live, bytes(20), cluster(20, block(1, 0, b'three'))]
(directory / 'live-damaged.mkv').write_bytes(header + unknown_size('18538067', b''.join(damaged)))

# A partially downloaded file, which ends partway through a block
blocks = [block(1, 0, b'one'), block(1, 10, b'two'), block(1, 20, b'three-is-cut-off')]
write('truncated.mkv', info, tracks(subtitle), cluster(0, *blocks), cut_off=8)

# The second line is at 2ms if the timestamp scale in Info is used, or 4ms if not
clusters = cluster(0, block(1, 0, b'one')) + cluster(4, block(1, 0, b'two'))
write(
    'void-crc.mkv',
    void,
    element('1549a966', crc + half_scale),
    void,
    tracks(crc, subtitle),
    clusters,
)
write('late-info.mkv', tracks(subtitle), clusters, element('1549a966', half_scale))

# A Void before the Segment, a file which starts at 10s, and a subtitle track
# with a (deprecated) TrackTimecodeScale of 2, which applies to the block's
# relative timestamp and duration but not the cluster's timestamp
video = track(1, 1, b'V_TEST')
scaled = track(2, 17, b'S_TEXT/UTF8', element('23314f', struct.pack('>d', 2.0)))
group = element('a0', element('a1', b'\x82\x01\xf4\x00sub') + uint_element('9b', 1000))
write(
    'timing.mkv',
    info,
    tracks(video, scaled),
    cluster(10000, block(1, 0, b'v'), group),
    before_segment=void,
)

# Tracks repeated as live muxers do, with a zlib-compressed CodecPrivate but
# uncompressed frames
encoding = uint_element('5032', 2) + uint_element('5033', 0) + element('5034', uint_element('4254', 0))
compressed = track(
    1,
    17,
    b'S_TEXT/UTF8',
    element('63a2', zlib.compress(b'private')) + element('6d80', element('6240', encoding)),
)
write(
    'repeated-tracks.mkv',
    info,
    tracks(compressed),
    tracks(compressed),
    cluster(0, block(1, 0, b'one')),
)
