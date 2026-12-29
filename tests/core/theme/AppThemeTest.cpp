#include "theme/AppTheme.h"

#include <QTest>
#include <iterator>

using AppTheme::Mode;
using AppTheme::Selection;

namespace {

// Copied from ky-ui a24f350 src/themes.js THEME_PALETTES and src/tokens.css
// (Busnes, Heather): bg, panel, ink, inkStrong, accent, accentSoft, line, buttonText,
// danger, warning, success. rgba accentSoft/line are flattened over panel.
struct KyUiRow
{
    const char* id;
    quint32 v[11];
};

const KyUiRow kKyUi[] = {
#if KY_BRAND_KROTRI
    {"heather-light", {0xF3F4F7, 0xFFFFFF, 0x4C5061, 0x1B1E2B, 0x5B4482, 0xECE8F5, 0xC8CBD6, 0xFFFFFF, 0xA8174E, 0x7A5F00, 0x267442}},
    {"heather-dark", {0x1E212B, 0x282C38, 0xBCC1D4, 0xEFF1F7, 0xBAA6E3, 0x35314A, 0x43485C, 0x1E212B, 0xFF8FB1, 0xFFD25E, 0x86EFAC}},
#else
    {"busnes-light", {0xF8F6F0, 0xFFFFFF, 0x566461, 0x182326, 0xBF3F18, 0xFBF0EC, 0xCCCFCF, 0xFFFFFF, 0xA8174E, 0x7A5F00, 0x267442}},
    {"busnes-dark", {0x182326, 0x1F2B2E, 0xB3BCB8, 0xF2EFE8, 0xF5865F, 0x2B2622, 0x525A5B, 0x182326, 0xFF8FB1, 0xFFD25E, 0x86EFAC}},
#endif
    {"light-matter", {0xF5EFE5, 0xFFF8EE, 0x4C3D32, 0x2D1F15, 0x805A39, 0xE2D0B8, 0xD4C7B5, 0xFFFFFF, 0xA8174E, 0x7A5F00, 0x267442}},
    {"dark-matter", {0x1D1B19, 0x292725, 0xCFC6BB, 0xF0E9DF, 0xC29A72, 0x49392C, 0x45403A, 0x24170F, 0xFF8FB1, 0xFFD25E, 0x86EFAC}},
    {"keystone-light", {0xF4F4F9, 0xFFFFFF, 0x4B4D63, 0x181926, 0x4C42B3, 0xEAE8FA, 0xCACAD9, 0xFFFFFF, 0xA8174E, 0x7A5F00, 0x267442}},
    {"keystone-dark", {0x13141F, 0x1C1E2E, 0xB5B8CF, 0xEFF0FA, 0xA59EFF, 0x28284A, 0x383A54, 0x13141F, 0xFF8FB1, 0xFFD25E, 0x86EFAC}},
    {"forest-light", {0xF3F6EF, 0xFCFDF9, 0x435342, 0x203322, 0x4B6B37, 0xE2EBDA, 0xC5D0BC, 0xFFFFFF, 0xA8174E, 0x7A5F00, 0x00737A}},
    {"forest", {0x142018, 0x1F2F24, 0xC7DBC7, 0xE3F0DF, 0x8FAA74, 0x3A5837, 0x4F694F, 0x12200F, 0xFF8FB1, 0xFFD25E, 0x6EE0D0}},
    {"damson-light", {0xF5F4F6, 0xFFFFFF, 0x504B57, 0x1F1B24, 0x882C5B, 0xF6E5EE, 0xCFC9D4, 0xFFFFFF, 0xBD2315, 0x7A5F00, 0x267442}},
    {"damson-dark", {0x1D1D26, 0x272733, 0xC2BFD0, 0xF2F0F7, 0xE391C2, 0x412A3B, 0x454457, 0x1D1D26, 0xFF9173, 0xFFD25E, 0x86EFAC}},
    {"paper", {0xECEFF4, 0xFFFFFF, 0x4C566A, 0x2E3440, 0x4A6A94, 0xDBE4EF, 0xC5CDD9, 0xFFFFFF, 0xA8174E, 0x7A5F00, 0x267442}},
    {"nord", {0x2E3440, 0x3B4252, 0xD8DEE9, 0xECEFF4, 0x88C0D0, 0x4A5B6B, 0x4C566A, 0x0D0F14, 0xECC4C8, 0xFFD25E, 0xBCD4AA}},
};

// The build's own pair: what the default is, and the pair it must not offer.
#if KY_BRAND_KROTRI
const QString kBrand = QStringLiteral("heather"), kBrandName = QStringLiteral("Heather");
const QString kOther = QStringLiteral("busnes"), kOtherName = QStringLiteral("Busnes");
#else
const QString kBrand = QStringLiteral("busnes"), kBrandName = QStringLiteral("Busnes");
const QString kOther = QStringLiteral("heather"), kOtherName = QStringLiteral("Heather");
#endif
const QString kDefaultPair = kBrand + QStringLiteral("-pair");

} // namespace

class AppThemeTest : public QObject
{
    Q_OBJECT

private slots:
    void pairsMatchKyUi();
    void halvesMatchKyUi();
    void palettesMatchKyUi();
    void avatarStops();
    void selectionForSavedValue_data();
    void selectionForSavedValue();
    void savedIdRoundTrips();
    void resolveFollowsMode();
    void systemPrefersDark();
    void halfSchemeMatchesLightness();
};

void AppThemeTest::pairsMatchKyUi()
{
    const QList<AppTheme::Pair>& pairs = AppTheme::pairs();
    QCOMPARE(pairs.size(), 6);
    const QStringList ids = {kDefaultPair, "matter-pair", "keystone-pair", "forest-pair", "damson-pair", "nord-pair"};
    const QStringList names = {kBrandName, "Matter", "Keystone", "Forest", "Damson", "Nord"};
    const QStringList lights = {kBrand + "-light", "light-matter", "keystone-light", "forest-light", "damson-light", "paper"};
    const QStringList darks = {kBrand + "-dark", "dark-matter", "keystone-dark", "forest", "damson-dark", "nord"};
    for (int i = 0; i < pairs.size(); ++i) {
        QCOMPARE(pairs[i].id, ids[i]);
        QCOMPARE(pairs[i].name, names[i]);
        QCOMPARE(pairs[i].lightId, lights[i]);
        QCOMPARE(pairs[i].darkId, darks[i]);
    }
    QCOMPARE(AppTheme::defaultPairId(), kDefaultPair);
    // The other brand's pair is not in this build at all.
    QVERIFY(!AppTheme::findPair(kOther + "-pair"));
#if KY_BRAND_KROTRI
    // Heather replaced Busnes: a saved Busnes half opens as the Heather one.
    QCOMPARE(AppTheme::findHalf(kOther + "-light")->id, kBrand + "-light");
    QCOMPARE(AppTheme::findHalf(kOtherName + " Dark")->id, kBrand + "-dark");
#else
    QVERIFY(!AppTheme::findHalf(kOther + "-light"));
    QVERIFY(!AppTheme::findHalf(kOtherName + " Dark"));
#endif
}

void AppThemeTest::halvesMatchKyUi()
{
    struct Row
    {
        const char* id;
        const char* name;
        bool dark;
        const char* pair;
        QStringList aliases;
    };
    const Row rows[] = {
#if KY_BRAND_KROTRI
        {"heather-light", "Heather Light", false, "heather-pair", {"busnes-light", "Busnes Light"}},
        {"heather-dark", "Heather Dark", true, "heather-pair", {"busnes-dark", "Busnes Dark"}},
#else
        {"busnes-light", "Busnes Light", false, "busnes-pair", {}},
        {"busnes-dark", "Busnes Dark", true, "busnes-pair", {}},
#endif
        {"light-matter", "Matter Light", false, "matter-pair", {"Light Matter"}},
        {"dark-matter", "Matter Dark", true, "matter-pair", {"Dark Matter", "Current"}},
        {"keystone-light", "Keystone Light", false, "keystone-pair", {}},
        {"keystone-dark", "Keystone Dark", true, "keystone-pair", {}},
        {"forest-light", "Forest Light", false, "forest-pair", {}},
        {"forest", "Forest Dark", true, "forest-pair", {"Forest"}},
        {"damson-light", "Damson Light", false, "damson-pair", {}},
        {"damson-dark", "Damson Dark", true, "damson-pair", {}},
        {"paper", "Nord Light", false, "nord-pair", {"Paper Clean"}},
        {"nord", "Nord Dark", true, "nord-pair", {"Nord", "Nord Slate"}},
    };
    const QList<AppTheme::Half>& halves = AppTheme::halves();
    QCOMPARE(halves.size(), qsizetype(std::size(rows)));
    for (qsizetype i = 0; i < halves.size(); ++i) {
        QCOMPARE(halves[i].id, QString::fromLatin1(rows[i].id));
        QCOMPARE(halves[i].name, QString::fromLatin1(rows[i].name));
        QCOMPARE(halves[i].dark, rows[i].dark);
        QCOMPARE(halves[i].pairId, QString::fromLatin1(rows[i].pair));
        QCOMPARE(halves[i].aliases, rows[i].aliases);
    }
}

void AppThemeTest::palettesMatchKyUi()
{
    QCOMPARE(std::size(kKyUi), size_t(12));
    for (const KyUiRow& row : kKyUi) {
        const AppTheme::Half* half = AppTheme::findHalf(QString::fromLatin1(row.id));
        QVERIFY2(half, row.id);
        const ThemePalette& p = half->palette;
        const quint32 got[11] = {p.bg, p.panel, p.ink, p.inkStrong, p.accent, p.accentSoft,
                                 p.line, p.onAccent, p.danger, p.warning, p.success};
        for (int i = 0; i < 11; ++i)
            QVERIFY2(got[i] == row.v[i], qPrintable(QStringLiteral("%1 field %2").arg(row.id).arg(i)));
    }
}

void AppThemeTest::avatarStops()
{
    // The brand's pair has Android's avatar gradient.
#if KY_BRAND_KROTRI
    QCOMPARE(AppTheme::findHalf(QStringLiteral("heather-light"))->palette.avatarEnd, 0x7D62A8u);
    QCOMPARE(AppTheme::findHalf(QStringLiteral("heather-dark"))->palette.avatarEnd, 0x8F78BFu);
#else
    const ThemePalette light = AppTheme::findHalf(QStringLiteral("busnes-light"))->palette;
    QCOMPARE(light.avatarStart, 0xBF3F18u);
    QCOMPARE(light.avatarEnd, 0xE65124u);
    QCOMPARE(light.avatarBorder, 0xBF3F18u);
    const ThemePalette dark = AppTheme::findHalf(QStringLiteral("busnes-dark"))->palette;
    QCOMPARE(dark.avatarStart, 0xF5865Fu);
    QCOMPARE(dark.avatarEnd, 0xF26A3Du);
    QCOMPARE(dark.avatarBorder, 0xF5865Fu);
#endif
    // Every half starts and rings in its accent.
    for (const AppTheme::Half& h : AppTheme::halves()) {
        QVERIFY2(h.palette.avatarStart == h.palette.accent, qPrintable(h.id));
        QVERIFY2(h.palette.avatarBorder == h.palette.accent, qPrintable(h.id));
    }
}

// The migration: every value an older build could have saved, plus the new IDs.
void AppThemeTest::selectionForSavedValue_data()
{
    QTest::addColumn<QString>("saved");
    QTest::addColumn<QString>("pairId");
    QTest::addColumn<int>("mode");

    const int system = int(Mode::System), light = int(Mode::Light), dark = int(Mode::Dark);
    // The brand's own halves: its pair with that half forced (owner rule).
    QTest::newRow("brand light") << kBrandName + " Light" << kDefaultPair << light;
    QTest::newRow("brand dark") << kBrandName + " Dark" << kDefaultPair << dark;
    // Krotri: a saved Busnes half keeps its light or dark. Ky: Heather is unknown.
#if KY_BRAND_KROTRI
    QTest::newRow("other brand's half") << kOtherName + " Dark" << kDefaultPair << dark;
    QTest::newRow("other brand's half id") << kOther + "-light" << kDefaultPair << light;
#else
    QTest::newRow("other brand's half") << kOtherName + " Dark" << kDefaultPair << system;
#endif
    QTest::newRow("other brand's pair") << kOther + "-pair" << kDefaultPair << system;
    // The old default.
    QTest::newRow("Follow system") << "Follow system" << kDefaultPair << system;
    // Old palettes that are now a half keep their look (pairs-spec: a saved
    // half applies that half).
    QTest::newRow("Dark Matter") << "Dark Matter" << "matter-pair" << dark;
    QTest::newRow("Light Matter") << "Light Matter" << "matter-pair" << light;
    QTest::newRow("Forest") << "Forest" << "forest-pair" << dark;
    // Removed palettes, and the retired Ocean and Ky pairs in every form a
    // build saved them, reset to the default following the system.
    for (const char* removed : {"Tropics", "Tropic Night", "Coffee", "Cyber Punk", "Neon Purple", "Space", "Sky", "Sun",
                                "Ocean", "White Cliffs", "Ocean Dark", "ocean", "white-cliffs", "ocean-pair",
                                "Patina Ky", "Polished Ky", "Ky Dark", "patina-ky", "polished-ky", "ky-pair"})
        QTest::newRow(removed) << removed << kDefaultPair << system;
    // Unknown, empty, case-mangled.
    QTest::newRow("garbage") << "Bogus" << kDefaultPair << system;
    QTest::newRow("empty") << "" << kDefaultPair << system;
    QTest::newRow("lowercase name") << "nord dark" << kDefaultPair << system;
    // What this build saves.
    QTest::newRow("pair id") << "nord-pair" << "nord-pair" << system;
    QTest::newRow("half id") << "forest-light" << "forest-pair" << light;
    QTest::newRow("new name") << "Damson Dark" << "damson-pair" << dark;
}

void AppThemeTest::selectionForSavedValue()
{
    QFETCH(QString, saved);
    QFETCH(QString, pairId);
    QFETCH(int, mode);
    QCOMPARE(AppTheme::selectionFor(saved), (Selection{pairId, Mode(mode)}));
}

void AppThemeTest::savedIdRoundTrips()
{
    for (const AppTheme::Pair& pair : AppTheme::pairs()) {
        for (Mode mode : {Mode::System, Mode::Light, Mode::Dark}) {
            const Selection s{pair.id, mode};
            QCOMPARE(AppTheme::selectionFor(AppTheme::savedId(s)), s);
        }
        QCOMPARE(AppTheme::savedId({pair.id, Mode::System}), pair.id);
        QCOMPARE(AppTheme::savedId({pair.id, Mode::Light}), pair.lightId);
        QCOMPARE(AppTheme::savedId({pair.id, Mode::Dark}), pair.darkId);
    }
}

void AppThemeTest::resolveFollowsMode()
{
    const auto name = [](const Selection& s, bool systemDark) { return AppTheme::resolve(s, systemDark).name; };
    QCOMPARE(name({"keystone-pair", Mode::System}, false), QStringLiteral("Keystone Light"));
    QCOMPARE(name({"keystone-pair", Mode::System}, true), QStringLiteral("Keystone Dark"));
    QCOMPARE(name({"keystone-pair", Mode::Light}, true), QStringLiteral("Keystone Light"));
    QCOMPARE(name({"keystone-pair", Mode::Dark}, false), QStringLiteral("Keystone Dark"));
    QCOMPARE(name({"no-such-pair", Mode::System}, true), kBrandName + " Dark");
    QCOMPARE(AppTheme::palette(QStringLiteral("Sky"), false), AppTheme::findHalf(kBrand + "-light")->palette);
    QCOMPARE(AppTheme::palette(QStringLiteral("Sky"), true), AppTheme::findHalf(kBrand + "-dark")->palette);
}

void AppThemeTest::systemPrefersDark()
{
    using AppTheme::SystemScheme;
    QVERIFY(AppTheme::systemPrefersDark(SystemScheme::Dark, 0xFFFFFF));
    QVERIFY(!AppTheme::systemPrefersDark(SystemScheme::Light, 0x000000));
    QVERIFY(AppTheme::systemPrefersDark(SystemScheme::Unknown, 0x202020));
    QVERIFY(!AppTheme::systemPrefersDark(SystemScheme::Unknown, 0xEFF0F1));
}

void AppThemeTest::halfSchemeMatchesLightness()
{
    for (const AppTheme::Half& h : AppTheme::halves()) {
        QVERIFY2(h.palette.isLight() == !h.dark, qPrintable(h.id));
        QVERIFY2(h.palette.preferredColorScheme() ==
                     (h.dark ? ThemePalette::ColorScheme::Dark : ThemePalette::ColorScheme::Light),
                 qPrintable(h.id));
    }
}

QTEST_APPLESS_MAIN(AppThemeTest)
#include "AppThemeTest.moc"
