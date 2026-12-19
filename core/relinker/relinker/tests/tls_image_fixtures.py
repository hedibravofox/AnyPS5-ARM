import struct

from test_optional_plt import fixture


TLS_LOAD = bytes.fromhex("66 66 66 64 48 8b 04 25 00 00 00 00")
TLS_AND_FOLLOWER = bytes.fromhex("64 48 8b 08 b8 2a 00 00 00 c3")
SEPARATE_FUNCTION = bytes.fromhex("b8 2a 00 00 00 c3")


def make_image(transfer, metadata, extent=None, body=None):
    image = fixture()
    image.extend(b"\x90" * 0x1000)
    struct.pack_into("<Q", image, 24, 0x1200)
    struct.pack_into("<I", image, 68, 6)
    image[0x1200:0x1300] = b"\x90" * 0x100
    target = 0x1240
    if transfer == "table":
        code = bytes.fromhex("31 c0 48 8d 0d") + struct.pack("<i", 0x780 - 0x1209)
        code += bytes.fromhex("48 63 04 81 48 01 c8 ff e0")
        struct.pack_into("<i", image, 0x780, target - 0x780)
    elif transfer == "register":
        code = bytes.fromhex("48 8d 05") + struct.pack("<i", target - 0x1207)
        code += bytes.fromhex("ff e0")
    elif transfer == "memory":
        code = bytes.fromhex("48 8d 0d") + struct.pack("<i", target - 0x1207)
        code += bytes.fromhex("48 89 4c 24 f8 ff 64 24 f8")
    else:
        raise ValueError(transfer)
    image[0x1200:0x1200 + len(code)] = code
    if body is None:
        body = TLS_LOAD + bytes.fromhex("8b 40 f0 c3")
    image[target:target + len(body)] = body
    image[0x1850:0x1850 + len(TLS_LOAD)] = TLS_LOAD
    struct.pack_into("<QQq", image, 0x700, 0x300, 8, 0x1200)
    struct.pack_into("<Q", image, 0x800, 42)
    struct.pack_into("<H", image, 56, 4 if metadata == "symbol" else 5)
    struct.pack_into("<IIQQQQQQ", image, 176, 7, 4, 0x800, 0x800, 0x800, 8, 16, 16)
    struct.pack_into("<IIQQQQQQ", image, 232 if metadata == "symbol" else 288, 1, 5, 0x1000, 0x1000, 0x1000, 0x1000, 0x1000, 0x1000)
    function_size = target + len(body) - 0x1200 if extent is None else extent
    if metadata == "unwind":
        struct.pack_into("<IIQQQQQQ", image, 232, 0x6474e550, 4, 0x980, 0x980, 0x980, 32, 32, 8)
        struct.pack_into("<II", image, 0x900, 12, 0)
        image[0x908:0x910] = bytes.fromhex("01 00 01 78 10 00 00 00")
        struct.pack_into("<IIQQ", image, 0x910, 20, 0x14, 0x1200, function_size)
        struct.pack_into("<BBBBQIQQ", image, 0x980, 1, 0, 3, 0, 0x900, 1, 0x1200, 0x910)
    elif metadata == "symbol":
        struct.pack_into("<IBBHQQ", image, 0x638, 0, 0x12, 0, 1, 0x1200, function_size)
        struct.pack_into("<IIII", image, 0x680, 1, 2, 1, 0)
        struct.pack_into("<qQqQ", image, 0x470, 4, 0x680, 0, 0)
        struct.pack_into("<QQ", image, 160, 0x90, 8)
        struct.pack_into("<Q", image, 152, 0x90)
    else:
        raise ValueError(metadata)
    return image


def make_entry_image(root=None):
    image = bytearray(0x1000)
    image[:16] = b"\x7fELF\x02\x01\x01" + bytes(9)
    struct.pack_into("<HHIQQQIHHHHHH", image, 16, 3, 62, 1, 0x200, 64, 0, 0, 64, 56, 3, 64, 0, 0)
    image[0x200:0x206] = bytes.fromhex("ff 25 fa 00 00 00")
    image[0x210:0x21a] = TLS_AND_FOLLOWER
    image[0x600:0x60a] = b"\x00borrowed\x00"

    relocations = [(0x300, 8, 0, 0x210)]
    extra_tags = []
    if root in ("relative", "access-start", "after-patch"):
        target = {"relative": 0x214, "access-start": 0x210, "after-patch": 0x21a}[root]
        relocations.append((0x308, 8, 0, target))
    if root == "after-patch":
        image[0x21a:0x220] = SEPARATE_FUNCTION
    elif root == "symbol":
        struct.pack_into("<IBBHQQ", image, 0x638, 1, 0x12, 0, 1, 0x214, 6)
        extra_tags.append((0x6100003f, 48))
    elif root == "lea":
        image[0x200:0x20d] = bytes.fromhex("48 8d 05 0d 00 00 00 ff 25 f3 00 00 00")
    elif root == "initializer":
        struct.pack_into("<Q", image, 0x308, 0x214)
        extra_tags.extend(((25, 0x308), (27, 8)))
    elif root == "relr":
        struct.pack_into("<Q", image, 0x308, 0x214)
        struct.pack_into("<Q", image, 0x780, 0x308)
        extra_tags.extend(((36, 0x780), (35, 8), (37, 8)))

    for index, (slot, kind, symbol, addend) in enumerate(relocations):
        struct.pack_into("<QQq", image, 0x700 + index * 24, slot, (symbol << 32) | kind, addend)
    tags = [(5, 0x600), (10, 10), (6, 0x620), (11, 24),
            (7, 0x700), (8, len(relocations) * 24), (9, 24), *extra_tags, (0, 0)]
    struct.pack_into("<IIQQQQQQ", image, 64, 1, 7, 0, 0, 0, len(image), len(image), 0x1000)
    struct.pack_into("<IIQQQQQQ", image, 120, 2, 6, 0x400, 0x400, 0x400, len(tags) * 16, len(tags) * 16, 8)
    struct.pack_into("<IIQQQQQQ", image, 176, 7, 4, 0x980, 0x980, 0x980, 8, 8, 8)
    for index, tag in enumerate(tags):
        struct.pack_into("<qQ", image, 0x400 + index * 16, *tag)
    return image


def add_alias(image, size, begin=0x1200):
    struct.pack_into("<IBBHQQ", image, 0x650, 0, 0x12, 0, 1, begin, size)
    struct.pack_into("<IIIII", image, 0x680, 1, 3, 1, 0, 0)
    return image
