import struct

from test_guest_intel_trampolines import PLAIN_SITE, guest_fixture
from test_guest_module_directories import module_with_symbol
from guest_import_fixtures import dynamic


def guest_with_tls(tls):
    image = guest_fixture(PLAIN_SITE)
    if not tls:
        return image
    struct.pack_into("<H", image, 56, 4)
    struct.pack_into("<IIQQQQQQ", image, 232,
                     7, 4, 0x980, 0x2380, 0x2380, 8, 0x40, 16)
    image[0x980:0x988] = bytes(range(1, 9))
    return image


def static_tls_getter(alignment, memory_size):
    image = module_with_symbol(True)
    struct.pack_into("<Q", image, 24, 0)
    strings = b"\0tls_value\0shared#A#B\0"
    image[0x800:0x800 + len(strings)] = strings
    struct.pack_into("<IBBHQQ", image, 0x898, 1, 0x06, 0, 1, 0, 8)
    code = b"\x48\x8b\x05" + struct.pack("<i", 0x2320 - 0x1007)
    code += b"\x64\x48\x8b\x80\0\0\0\0\xc3"
    struct.pack_into("<IBBHQQ", image, 0x8b0, 11, 0x12, 0, 1, 0x1000, len(code))
    image[0x400:0x400 + len(code)] = code
    struct.pack_into("<IIIIII", image, 0x840, 1, 3, 2, 0, 0, 0)
    struct.pack_into("<QQq", image, 0x900, 0x2320, (1 << 32) | 18, 0)
    tags = [(5, 0x2200), (10, len(strings)), (6, 0x2280), (11, 24),
            (4, 0x2240), (7, 0x2300), (8, 24), (9, 24)]
    dynamic(image, 0x600, 176, tags)
    struct.pack_into("<H", image, 56, 4)
    struct.pack_into("<IIQQQQQQ", image, 232, 7, 4, 0x980, 0x2380, 0x2380, 8, memory_size, alignment)
    struct.pack_into("<Q", image, 0x980, 42)
    return image
