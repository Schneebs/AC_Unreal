"""Package the shared oak for the existing Retail-994 TT/FacilityWall mod folder."""
import argparse
import io
import struct
from pathlib import Path

from PIL import Image


# Toolkit hashes of the decoded 994 INDEX16 textures, using their authored palette.
# Columns: ARGB8888, XRGB8888 (zero X), BGR24, RGB565, ARGB1555, XRGB1555 (zero X), ARGB4444.
LEG_KEYS = (
    # 0600392E (128 square) and 0600392F (64 square)
    "81D9BBCA35EAA6E7 3BBAF2707FD6C197 C3C449889498AD31 CA78E27CFB76FD6B 141CC1F508B5EEF6 36E47E3057E9F9C6 CDBECCD5F0B80B35",
    "69246B1734FAED59 A8EBF1CF4A3FC1E3 C514CA1E6BF2C04D 51589E5DC2AB8297 CEBB913B41D1C5A9 169C98EDE0616C48 D0DD57AA1E3049FE",
)
TOP_KEYS = (
    # 06003930 (128 square) and 06003931 (64 square)
    "687428C3F3E98A88 19E0DAC115F783B2 FE107D8F7B88780A 3E1B29F572AA1B73 FFC618981395F103 9CCA06FF936CFF80 676DC619D89D8996",
    "7D1CBEF335DA9A20 00570A07A1232A0F 1AAF8CC470A97B0D 6B016054FBE65D84 1A62574DB049D988 5D26E77D40C9348C AD652511452C11E3",
)


def dds_mips(im):
    blocks = bytearray()
    n = im.width
    assert im.size == (n,n) and n & (n-1) == 0
    for level in range(n.bit_length()):
        size = n >> level
        mip = im.resize((size,size), Image.Resampling.LANCZOS)
        stream = io.BytesIO()
        mip.save(stream, "DDS", pixel_format="DXT1")
        blocks.extend(stream.getvalue()[128:])
    header = struct.pack("<31I", 124, 0xA1007, n, n, n*n//2, 0, n.bit_length(), *([0]*11),
                         32, 4, int.from_bytes(b"DXT1","little"), *([0]*5), 0x401008, 0, 0, 0, 0)
    return b"DDS " + header + blocks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="isolated Retail-994 TT/FacilityWall mod folder")
    args = parser.parse_args()
    grain = Image.open(Path(__file__).with_name("FacilityOak.png")).convert("RGB")
    top = dds_mips(grain)
    leg = dds_mips(grain.transpose(Image.Transpose.ROTATE_90))
    args.output.mkdir(parents=True, exist_ok=True)
    for contents, rows in ((leg, LEG_KEYS), (top, TOP_KEYS)):
        for row in rows:
            for key in row.split():
                (args.output / (key + ".dds")).write_bytes(contents)


if __name__ == "__main__":
    main()
