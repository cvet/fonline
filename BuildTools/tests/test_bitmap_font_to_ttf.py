from __future__ import annotations

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]
ENGINE_ROOT = BUILDTOOLS_DIR.parent
sys.path.insert(0, str(BUILDTOOLS_DIR))

try:
    import bitmap_font_to_ttf  # noqa: E402
    from fontTools.ttLib import TTFont  # noqa: E402
    from PIL import Image  # noqa: E402

    SKIP_REASON = ""
except ImportError as exception:
    SKIP_REASON = (
        "the bitmap-font converter needs fontTools, Pillow, numpy and potracer "
        f"(python -m pip install fonttools pillow numpy potracer): {exception}"
    )

# Glyph rows: '#' is an inked pixel, 'r' and 'g' are the red and green ink of the colored font
GLYPH_A = ("..#..", ".#.#.", "#...#", "#####", "#...#", "#...#", "#...#")
GLYPH_B = ("####.", "#...#", "####.", "#...#", "#...#", "#...#", "####.")
SPACE_ADVANCE = 3
LETTER_ADVANCE = 6
LINE_HEIGHT = 9
LINE_GAP = 1
NATIVE_SIZE = LINE_HEIGHT + LINE_GAP
TOP_ROW = 1


def _paint(image: "Image.Image", left: int, rows: tuple[str, ...], palette: dict[str, tuple[int, int, int, int]]) -> None:
    for y, row in enumerate(rows):
        for x, mark in enumerate(row):
            if mark in palette:
                image.putpixel((left + x, 1 + y), palette[mark])


def _write_source(
    directory: Path, name: str, *, colored: bool, line_gap: int = LINE_GAP, letters: str = "AB"
) -> Path:
    """Write a two-letter bitmap font plus a space; the colored one paints A in red and B in green."""
    atlas = Image.new("RGBA", (16, 10), (0, 0, 0, 0))
    ink = (255, 255, 255, 255)
    first = {"#": (255, 0, 0, 255)} if colored else {"#": ink}
    second = {"#": (0, 255, 0, 255)} if colored else {"#": ink}
    _paint(atlas, 1, GLYPH_A, first)
    _paint(atlas, 8, GLYPH_B, second)
    image_name = f"{name}.png"
    atlas.save(directory / image_name)

    # A grey source ends the image name with an asterisk: the pixels are a coverage mask drawn in the text color
    header_image = image_name if colored else f"{image_name}*"
    lines = [
        "Version 2",
        f"Image {header_image}",
        f"LineHeight {LINE_HEIGHT}",
        f"YAdvance {line_gap}",
        "",
        "Letter ' '",
        "  PositionX 0",
        "  PositionY 0",
        "  Width 0",
        "  Height 0",
        f"  XAdvance {SPACE_ADVANCE}",
    ]

    for letter in letters:
        left = 8 if letter == "B" else 1
        lines.extend(
            [
                "",
                f"Letter '{letter}'",
                f"  PositionX {left}",
                "  PositionY 1",
                "  Width 5",
                "  Height 7",
                "  OffsetX 0",
                f"  OffsetY {-TOP_ROW}",
                f"  XAdvance {LETTER_ADVANCE}",
            ]
        )

    lines.extend(["", "End", ""])
    source = directory / f"{name}.fofnt"
    source.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    return source


def _convert(source: Path, output: Path, *extra: str) -> int:
    arguments = [str(source), str(output), "--family", "Synthetic", *extra]
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        return bitmap_font_to_ttf.main(arguments)


@unittest.skipIf(SKIP_REASON, SKIP_REASON)
class BitmapFontConverterTests(unittest.TestCase):
    def setUp(self) -> None:
        self._directory = tempfile.TemporaryDirectory()
        self.addCleanup(self._directory.cleanup)
        self.directory = Path(self._directory.name)

    def _convert_font(self, name: str, *, colored: bool) -> tuple[Path, "TTFont"]:
        source = _write_source(self.directory, name, colored=colored)
        output = self.directory / f"{name}.ttf"
        self.assertEqual(_convert(source, output), 0)
        return output, TTFont(output)

    def test_single_color_font_embeds_a_native_size_strike(self) -> None:
        _, font = self._convert_font("Single", colored=False)

        self.assertEqual(font["head"].unitsPerEm, NATIVE_SIZE * 100)
        self.assertEqual(
            sorted(font.getBestCmap()), [ord(" "), ord("A"), ord("B")]
        )
        advances = {
            codepoint: font["hmtx"][name][0]
            for codepoint, name in font.getBestCmap().items()
        }
        self.assertEqual(
            advances,
            {
                ord(" "): SPACE_ADVANCE * 100,
                ord("A"): LETTER_ADVANCE * 100,
                ord("B"): LETTER_ADVANCE * 100,
            },
        )

        # Capitals end on row 8, so the baseline sits eight rows below the line top
        ascent = TOP_ROW + len(GLYPH_A)
        self.assertEqual(font["hhea"].ascent, ascent * 100)
        self.assertEqual(font["hhea"].descent, -(LINE_HEIGHT - ascent) * 100)
        self.assertEqual(font["hhea"].lineGap, LINE_GAP * 100)

        self.assertNotIn("COLR", font)
        self.assertNotIn("CPAL", font)
        strikes = font["EBLC"].strikes
        self.assertEqual(len(strikes), 1)
        size = strikes[0].bitmapSizeTable
        self.assertEqual((size.ppemX, size.ppemY, size.bitDepth), (NATIVE_SIZE, NATIVE_SIZE, 8))

        bitmap = font["EBDT"].strikeData[0][font.getBestCmap()[ord("A")]]
        self.assertEqual((bitmap.metrics.width, bitmap.metrics.height), (5, 7))
        self.assertEqual(bitmap.metrics.BearingX, 0)
        self.assertEqual(bitmap.metrics.BearingY, ascent - TOP_ROW)
        self.assertEqual(bitmap.metrics.Advance, LETTER_ADVANCE)
        expected = bytes(255 if mark == "#" else 0 for row in GLYPH_A for mark in row)
        self.assertEqual(bytes(bitmap.imageData), expected)

        outline = font["glyf"][font.getBestCmap()[ord("A")]]
        self.assertGreater(outline.numberOfContours, 0)

    def test_color_font_carries_color_layers_instead_of_a_strike(self) -> None:
        _, font = self._convert_font("Colored", colored=True)

        self.assertIn("COLR", font)
        self.assertIn("CPAL", font)
        self.assertNotIn("EBLC", font)
        self.assertNotIn("EBDT", font)
        self.assertEqual(font["head"].unitsPerEm, NATIVE_SIZE * 100)

        palette = font["CPAL"].palettes[0]
        colors = {(round(c.red), round(c.green), round(c.blue), round(c.alpha)) for c in palette}
        self.assertEqual(colors, {(255, 0, 0, 255), (0, 255, 0, 255)})

        cmap = font.getBestCmap()
        layers = font["COLR"].ColorLayers
        for letter, expected in (("A", (255, 0, 0, 255)), ("B", (0, 255, 0, 255))):
            letter_layers = layers[cmap[ord(letter)]]
            self.assertEqual(len(letter_layers), 1)
            color = palette[letter_layers[0].colorID]
            self.assertEqual(
                (round(color.red), round(color.green), round(color.blue), round(color.alpha)),
                expected,
            )

        # The base glyph keeps the traced silhouette for renderers without color support
        self.assertGreater(font["glyf"][cmap[ord("A")]].numberOfContours, 0)
        self.assertEqual(font["hmtx"][cmap[ord("A")]][0], LETTER_ADVANCE * 100)

    def test_output_is_deterministic_and_check_detects_a_stale_face(self) -> None:
        source = _write_source(self.directory, "Stable", colored=False)
        first = self.directory / "first.ttf"
        second = self.directory / "second.ttf"

        self.assertEqual(_convert(source, first), 0)
        self.assertEqual(_convert(source, second), 0)
        self.assertEqual(first.read_bytes(), second.read_bytes())
        self.assertEqual(_convert(source, first, "--check"), 0)

        stale = bytearray(first.read_bytes())
        stale[-1] ^= 0xFF
        first.write_bytes(bytes(stale))
        self.assertEqual(_convert(source, first, "--check"), 1)
        self.assertEqual(_convert(source, self.directory / "missing.ttf", "--check"), 1)

    def test_style_is_written_into_the_face(self) -> None:
        source = _write_source(self.directory, "Styled", colored=False)
        output = self.directory / "styled.ttf"

        self.assertEqual(_convert(source, output, "--style", "Bold"), 0)
        face = TTFont(output)
        self.assertEqual(face["name"].getDebugName(1), "Synthetic")
        self.assertEqual(face["name"].getDebugName(2), "Bold")
        self.assertEqual(face["OS/2"].usWeightClass, 700)

    def test_extra_strike_draws_another_size_of_the_same_glyphs(self) -> None:
        source = _write_source(self.directory, "Main", colored=False)
        larger = _write_source(self.directory, "Larger", colored=False, line_gap=4, letters="B")
        smaller = _write_source(self.directory, "Smaller", colored=False, line_gap=0)
        output = self.directory / "drawn.ttf"

        self.assertEqual(_convert(source, output, "--strike", str(larger), "--strike", str(smaller)), 0)
        self.assertEqual(
            _convert(source, output, "--strike", str(larger), "--strike", str(smaller), "--check"), 0
        )
        self.assertEqual(_convert(source, output, "--check"), 1)

        font = TTFont(output)
        self.assertEqual(font["head"].unitsPerEm, NATIVE_SIZE * 100)
        sizes = [strike.bitmapSizeTable.ppemY for strike in font["EBLC"].strikes]
        self.assertEqual(sizes, [LINE_HEIGHT, NATIVE_SIZE, LINE_HEIGHT + 4])

        # The larger size draws only B: A has no bitmap there and is drawn from its outline
        cmap = font.getBestCmap()
        drawn = [
            {letter for letter in "AB" if cmap[ord(letter)] in strike}
            for strike in font["EBDT"].strikeData
        ]
        self.assertEqual(drawn, [{"A", "B"}, {"A", "B"}, {"B"}])
        bitmap = font["EBDT"].strikeData[2][cmap[ord("B")]]
        self.assertEqual(bitmap.metrics.Advance, LETTER_ADVANCE)
        self.assertEqual(
            bytes(bitmap.imageData), bytes(255 if mark == "#" else 0 for row in GLYPH_B for mark in row)
        )

    def test_extra_strike_must_fit_the_main_source(self) -> None:
        source = _write_source(self.directory, "Main", colored=False, letters="A")
        colored = _write_source(self.directory, "Colored", colored=True)
        same_size = _write_source(self.directory, "Same", colored=False, letters="A")
        other_glyph = _write_source(self.directory, "Other", colored=False, line_gap=4)
        other_size = _write_source(self.directory, "Size", colored=False, line_gap=4, letters="A")
        output = self.directory / "rejected.ttf"

        for main, extra, message in (
            (source, same_size, "two sources draw the 10 px size"),
            (source, other_glyph, r"does not have: U\+0042"),
            (colored, other_size, "needs a single-colour font"),
            (other_size, colored, "needs a single-colour font"),
        ):
            with self.subTest(message=message), self.assertRaisesRegex(ValueError, message):
                _convert(main, output, "--strike", str(extra))

        self.assertFalse(output.exists())

    def test_outlines_of_another_face_replace_the_traced_ones(self) -> None:
        # The donor draws the same pixels on a smaller em, so its outlines grow with the larger native size
        donor = self.directory / "donor.ttf"
        self.assertEqual(_convert(_write_source(self.directory, "Donor", colored=False, letters="A"), donor), 0)
        source = _write_source(self.directory, "Target", colored=False, line_gap=11)
        traced = self.directory / "traced.ttf"
        output = self.directory / "outlined.ttf"

        self.assertEqual(_convert(source, traced), 0)
        self.assertEqual(_convert(source, output, "--outlines", str(donor)), 0)

        def bounds(path: Path, letter: str) -> tuple[int, int, int, int]:
            face = TTFont(path)
            glyph = face["glyf"][face.getBestCmap()[ord(letter)]]
            return glyph.xMin, glyph.yMin, glyph.xMax, glyph.yMax

        scale = (LINE_HEIGHT + 11) // NATIVE_SIZE
        self.assertEqual(scale, 2)
        self.assertEqual(bounds(output, "A"), tuple(scale * value for value in bounds(donor, "A")))
        self.assertEqual(bounds(output, "B"), bounds(traced, "B"))
        strike = TTFont(output)["EBLC"].strikes[0].bitmapSizeTable
        self.assertEqual(strike.ppemY, LINE_HEIGHT + 11)

    def test_native_size_outside_the_strike_range_is_rejected(self) -> None:
        source = _write_source(self.directory, "Huge", colored=False)
        text = source.read_text(encoding="utf-8").replace(
            f"YAdvance {LINE_GAP}", "YAdvance 300"
        )
        source.write_text(text, encoding="utf-8", newline="\n")

        with self.assertRaisesRegex(ValueError, "out of the 1..255 range"):
            with contextlib.redirect_stdout(io.StringIO()):
                bitmap_font_to_ttf.main([str(source), str(self.directory / "huge.ttf"), "--family", "Huge"])


if __name__ == "__main__":
    unittest.main()
