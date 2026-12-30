#!/usr/bin/env python3
"""Write a PS1 memory card: a formatted one, with none, some or all of its blocks taken.

Usage: make_full_card.py SRC DST [COUNT]
       make_full_card.py SRC DST beside COUNT [before]

SRC is a formatted 131072-byte card image (starts with "MC"), or "-" for the
blank one (blank_card); DST is SRC
with directory frames 1..COUNT (default 15, every block; 0 for none) replaced by
one-block saves of a foreign product code, BASLUS-00000Fnn, and blocks
1..COUNT replaced by an "SC" title header naming FOREIGN nn, the rest of
each block zero. Each directory frame holds state 0x51 (in use, first
block), size 8192, next-block link 0xFFFF and the XOR checksum of its
first 127 bytes in byte 127. The broken-sector list and the write-test
frame (block 0 frame 63) are copied from SRC unchanged.

"beside" keeps what SRC holds and puts COUNT foreign saves into its first free
blocks. With "before" the one save SRC holds, in block 1, moves behind them: the
game then finds its own after COUNT others and reads other sectors.

The output depends only on SRC and the arguments, so a recipe that boots it
regenerates it instead of committing it.
"""
import sys

CARD_SIZE = 131072
BLOCK_SIZE = 8192
FRAME_SIZE = 128


def checked(head):
    """Return the frame that starts with HEAD, zero to its last byte, the XOR of the others."""
    x = 0
    for b in head:
        x ^= b
    return head.ljust(FRAME_SIZE - 1, b'\0') + bytes([x])


def blank_card():
    """Return the card that is formatted and holds no save.

    Frame 0 is the header, frames 1..15 are free directory entries, frames
    16..35 an empty broken-sector list. Frame 63 is written by a game as a
    test: here it holds what Spyro 2 leaves there."""
    card = checked(b'MC') + checked(b'\xA0' + b'\0' * 7 + b'\xFF\xFF') * 15 + checked(b'\xFF' * 4) * 20
    card = card.ljust(63 * FRAME_SIZE, b'\0') + bytes.fromhex('03000000800c5a2708004003' + '00' * 84 + '02' + '00' * 7 + 'ff')
    return card.ljust(CARD_SIZE, b'\0')


def put_foreign(card, n, block):
    """Put the foreign save number N into BLOCK of CARD: its directory frame and its data."""
    name = b'BASLUS-00000F%02d' % n
    head = (0x51).to_bytes(4, 'little') + BLOCK_SIZE.to_bytes(4, 'little') + b'\xFF\xFF' + name
    card[block * FRAME_SIZE:(block + 1) * FRAME_SIZE] = checked(head)
    # "SC", the icon's display flag (one static frame), the save's block count, its title.
    data = b'SC\x11\x01' + ('FOREIGN %02d' % n).encode('ascii')
    card[block * BLOCK_SIZE:(block + 1) * BLOCK_SIZE] = data.ljust(BLOCK_SIZE, b'\0')


def free_blocks(card, count, before):
    """Return COUNT free blocks of CARD, lowest first; with BEFORE its one save has moved from block 1 behind them. None when it cannot be done."""
    used = [n for n in range(1, 16) if card[n * FRAME_SIZE] & 0xF0 == 0x50]
    if before:
        if used != [1] or count > 14:
            return None
        for size in (FRAME_SIZE, BLOCK_SIZE):
            card[(count + 1) * size:(count + 2) * size] = card[size:2 * size]
        return list(range(1, count + 1))
    free = [n for n in range(1, 16) if n not in used][:count]
    return free if len(free) == count else None


def main(argv):
    """Write DST from SRC; return the process exit status."""
    rest = argv[3:]
    beside, before = rest[:1] == ['beside'], rest[2:] == ['before']
    if beside:
        rest = rest[1:2] if len(rest) == 2 or before else ['']
    if len(argv) < 3 or len(rest) > 1 or (rest and not rest[0].isdigit()):
        sys.stderr.write(__doc__)
        return 64
    src, dst = argv[1], argv[2]
    count = int(rest[0]) if rest else 15
    if not 0 <= count <= 15:
        sys.stderr.write('make_full_card: COUNT must be 0..15\n')
        return 64
    if src == '-':
        card = bytearray(blank_card())
    else:
        with open(src, 'rb') as f:
            card = bytearray(f.read())
    if len(card) != CARD_SIZE or card[:2] != b'MC':
        sys.stderr.write('make_full_card: %s is not a formatted %d-byte card\n'
                         % (src, CARD_SIZE))
        return 2
    blocks = free_blocks(card, count, before) if beside else list(range(1, count + 1))
    if blocks is None:
        sys.stderr.write('make_full_card: %s has no room for %d foreign saves as asked\n' % (src, count))
        return 2
    for n, block in enumerate(blocks, 1):
        put_foreign(card, n, block)
    with open(dst, 'wb') as f:
        f.write(card)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
