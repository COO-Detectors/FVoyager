// Archon plugin: .acf parsing, tap lines and the frame layout
// (plugins/archon/ArchonConfig.h). Cutting the taps out: test_image_split.cpp.

#include "testing.h"

#include "ArchonConfig.h"

#include <stdexcept>
#include <string>

using namespace fv::plugins::archon;

namespace {

// The keys that matter, written the way the Archon GUI and editors do:
// stray spaces, quotes, other sections (as deimos.acf).
const char* const kDeimos = R"([CONFIG]
    BIGBUF        = 0
SAMPLEMODE    = 1
FRAMEMODE=2
TAPLINE0="AM37L,1,100"
TAPLINE1="AM38R,1,100"
TAPLINE2="AM39L,1,100"
TAPLINE3="AM40R,1,100"
TAPLINE4="AM41L,1,100"
TAPLINE5="AM42R,1,100"
TAPLINE6="AM43L,1,100"
TAPLINE7="AM44R,1,100"
TAPLINE8="AM54L,1,100"
TAPLINE9="AM53R,1,100"
TAPLINE10="AM52L,1,100"
TAPLINE11="AM51R,1,100"
TAPLINE12="AM50L,1,100"
TAPLINE13="AM49R,1,100"
TAPLINE14="AM48L,1,100"
TAPLINE15="AM47R,1,100"
TAPLINES=16
LINECOUNT=4124
PIXELCOUNT=1094
LINE0=StartSeqSummitMode:
LINE1="STATE000; CALL InitialSetup"
[SYSTEM]
MOD1_TYPE=16
[MODE_FCS]
ACF:FRAMEMODE=0
ACF:TAPLINES=2
)";

void testParseAcf() {
    const AcfFile acf = parseAcf(kDeimos);
    FV_CHECK(acf.find("config", "bigbuf") && *acf.find("CONFIG", "BIGBUF") == "0");
    FV_CHECK(acf.find("CONFIG", "TAPLINE0") && *acf.find("CONFIG", "TAPLINE0") == "AM37L,1,100");
    FV_CHECK(acf.find("CONFIG", "LINE1") && *acf.find("CONFIG", "LINE1") == "STATE000; CALL InitialSetup");
    FV_CHECK(acf.find("SYSTEM", "MOD1_TYPE") && *acf.find("SYSTEM", "MOD1_TYPE") == "16");
    FV_CHECK(acf.find("MODE_FCS", "ACF:FRAMEMODE") && *acf.find("MODE_FCS", "ACF:FRAMEMODE") == "0");
    FV_CHECK(!acf.find("CONFIG", "ACF:FRAMEMODE"));   // the mode does not override [CONFIG]
    FV_CHECK(!acf.find("CONFIG", "NOPE") && !acf.find("NOPE", "TAPLINES"));

    // A pasted [CONFIG] body without its header, with comments and CRLF.
    const AcfFile pasted = parseAcf("; from the GUI\r\nTAPLINES=1\r\nTAPLINE0 = \"AD1L, 1.0, 100\"\r\n# done\r\n");
    FV_CHECK(pasted.find("CONFIG", "TAPLINE0") && *pasted.find("CONFIG", "TAPLINE0") == "AD1L, 1.0, 100");
}

void testTapLine() {
    Tap t = parseTapLine("AM38R,1,100");
    FV_CHECK(t.name == "AM38R" && t.adm && t.channel == 38 && t.rightToLeft && t.gain == 1.0 && t.offset == 100);
    t = parseTapLine(" AD1L, -2.5, 0 ");   // the manual's example has spaces
    FV_CHECK(t.name == "AD1L" && !t.adm && t.channel == 1 && !t.rightToLeft && t.gain == -2.5 && t.offset == 0);
    t = parseTapLine("ad16r");             // gain and offset left out
    FV_CHECK(t.channel == 16 && t.rightToLeft && t.gain == 1.0 && t.offset == 0);
    FV_CHECK_THROWS(parseTapLine("AD17L,1,0"), std::invalid_argument);   // ADC channels 1-16
    FV_CHECK_THROWS(parseTapLine("AM73L,1,0"), std::invalid_argument);   // ADM channels 1-72
    FV_CHECK_THROWS(parseTapLine("AM0L"), std::invalid_argument);
    FV_CHECK_THROWS(parseTapLine("AM5X,1,0"), std::invalid_argument);
    FV_CHECK_THROWS(parseTapLine("XX5L,1,0"), std::invalid_argument);
    FV_CHECK_THROWS(parseTapLine("AD2L,fast,0"), std::invalid_argument);
    FV_CHECK_THROWS(parseTapLine("AD2L,1,1.5"), std::invalid_argument);
    FV_CHECK_THROWS(parseTapLine("AD2L,1,0,9"), std::invalid_argument);
}

void testReadConfig() {
    const ArchonConfig c = readConfig(parseAcf(kDeimos));
    FV_CHECK(c.taps.size() == 16 && c.pixelCount == 1094 && c.lineCount == 4124);
    FV_CHECK(c.frameMode == FrameMode::Split && c.hdr);
    FV_CHECK(c.taps[8].name == "AM54L" && c.taps[15].channel == 47);

    // Defaults: FRAMEMODE 0, SAMPLEMODE 0.
    const ArchonConfig d = readConfig(parseAcf("TAPLINES=1\nTAPLINE0=\"AD1L,1,100\"\nPIXELCOUNT=10\nLINECOUNT=5\n"));
    FV_CHECK(d.frameMode == FrameMode::Top && !d.hdr && d.taps.size() == 1);

    FV_CHECK_THROWS(readConfig(parseAcf("PIXELCOUNT=10\nLINECOUNT=5\n")), std::invalid_argument);   // no TAPLINES
    FV_CHECK_THROWS(readConfig(parseAcf("TAPLINES=2\nTAPLINE0=AD1L\nPIXELCOUNT=10\nLINECOUNT=5\n")),
                    std::invalid_argument);                                                           // no TAPLINE1
    FV_CHECK_THROWS(readConfig(parseAcf("TAPLINES=1\nTAPLINE0=AD1L\nLINECOUNT=5\n")), std::invalid_argument);
    FV_CHECK_THROWS(readConfig(parseAcf("TAPLINES=1\nTAPLINE0=AD1L\nPIXELCOUNT=0\nLINECOUNT=5\n")),
                    std::invalid_argument);
    FV_CHECK_THROWS(readConfig(parseAcf("TAPLINES=1\nTAPLINE0=AD1L\nPIXELCOUNT=4\nLINECOUNT=5\nFRAMEMODE=3\n")),
                    std::invalid_argument);
    FV_CHECK_THROWS(readConfig(parseAcf("TAPLINES=1\nTAPLINE0=AD1L\nPIXELCOUNT=4\nLINECOUNT=5\nSAMPLEMODE=2\n")),
                    std::invalid_argument);
    try {
        readConfig(parseAcf("TAPLINES=1\nTAPLINE0=AD99L\nPIXELCOUNT=4\nLINECOUNT=5\n"));
        FV_CHECK(false);
    } catch (const std::invalid_argument& e) {
        FV_CHECK(std::string(e.what()).find("TAPLINE0") != std::string::npos);   // says which line
    }
}

void testFrameLayout() {
    const ArchonConfig c = readConfig(parseAcf(kDeimos));
    const FrameLayout l = frameLayout(c);
    FV_CHECK(l.width == 8 * 1094 && l.height == 2 * 4124 && l.blocks.size() == 16);
    // First half, taps 0-7, from FITS row 1 (the start of the Archon's
    // buffer, the top of the Archon GUI's window), filled from row 1 up:
    // AM37L at the bottom left in FITS. L taps start at the left, R at the right.
    FV_CHECK(l.blocks[0].x0 == 0 && l.blocks[0].y0 == 0 && !l.blocks[0].flipX && !l.blocks[0].flipY);
    FV_CHECK(l.blocks[1].x0 == 1094 && l.blocks[1].y0 == 0 && l.blocks[1].flipX && !l.blocks[1].flipY);
    FV_CHECK(l.blocks[7].x0 == 7 * 1094 && l.blocks[7].flipX);
    // Second half, taps 8-15, again from the left, filled from the last row down.
    FV_CHECK(l.blocks[8].x0 == 0 && l.blocks[8].y0 == 4124 && l.blocks[8].flipY && !l.blocks[8].flipX);
    FV_CHECK(l.blocks[15].x0 == 7 * 1094 && l.blocks[15].y0 == 4124 && l.blocks[15].flipY && l.blocks[15].flipX);

    FV_CHECK(checkFrame(c, l, 8752, 8248, 32).empty());
    FV_CHECK(checkFrame(c, l, 8752, 8250, 32).size() == 1);   // the example frame: another LINECOUNT
    FV_CHECK(checkFrame(c, l, 8752, 8248, 16).size() == 1);   // HDR config, 16-bit image

    // Top and bottom: one row.
    ArchonConfig t = c;
    t.frameMode = FrameMode::Top;
    t.hdr = false;
    FrameLayout lt = frameLayout(t);
    FV_CHECK(lt.width == 16 * 1094 && lt.height == 4124 && !lt.blocks[15].flipY && lt.blocks[15].x0 == 15 * 1094 &&
             lt.blocks[15].y0 == 0);
    FV_CHECK(checkFrame(t, lt, 16 * 1094, 4124, 16).empty());
    FV_CHECK(checkFrame(t, lt, 16 * 1094, 4124, 32).size() == 1);
    t.frameMode = FrameMode::Bottom;
    FV_CHECK(frameLayout(t).blocks[0].flipY && frameLayout(t).height == 4124);

    // Split with an odd count: the first row takes the extra tap.
    ArchonConfig odd = c;
    odd.taps.resize(3);
    const FrameLayout lo = frameLayout(odd);
    FV_CHECK(lo.width == 2 * 1094 && lo.height == 2 * 4124 && lo.blocks[1].y0 == 0 && lo.blocks[2].y0 == 4124 &&
             lo.blocks[2].x0 == 0);
    // One tap in split mode: a single row, filled from row 1 up.
    odd.taps.resize(1);
    FV_CHECK(frameLayout(odd).height == 4124 && frameLayout(odd).blocks[0].y0 == 0 && !frameLayout(odd).blocks[0].flipY);
}

/// Two taps of one name (never from a real configuration) stay apart.
void testNames() {
    ArchonConfig c;
    c.taps = {parseTapLine("AD1L"), parseTapLine("AD2R"), parseTapLine("AD1L")};
    c.pixelCount = 3;
    c.lineCount = 2;
    const FrameLayout l = frameLayout(c);
    FV_CHECK(l.blocks[0].name == "AD1L" && l.blocks[1].name == "AD2R" && l.blocks[2].name == "AD1L#2");
}

} // namespace

int main() {
    fv::test::run("acf parsing", testParseAcf);
    fv::test::run("tap lines", testTapLine);
    fv::test::run("configuration", testReadConfig);
    fv::test::run("frame layout", testFrameLayout);
    fv::test::run("layer names", testNames);
    return fv::test::report();
}
