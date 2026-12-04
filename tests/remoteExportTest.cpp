/**
 * @file remoteExportTest.cpp
 * @brief P7: писатель выбирается по данным семейства целевой модели (правило 6), право записи
 *        решает `canWriteTo()` (W1), текст отказа называет модель и писателя (правило 18).
 *
 * Красное — выбор писателя по семейству. Зелёное — байты 900 остаются прежними:
 * `exportForRemote()` использует тот же писатель UserXml, что и `toEzHex(true)`.
 * Ожидания следуют из фикстур, собранных в коде (правило 19).
 */

#include "configFixtures.h"

#include "harmony/core/configDocument.h"
#include "harmony/core/remoteFamily.h"
#include "harmony/core/writePolicy.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace {

using harmony::ConfigDocument;
using harmony::ErrorCode;

/// XML-документ с целевой моделью; identity — по умолчанию (15/61), как у нового проекта.
harmony::Result<ConfigDocument> documentWithTarget(const std::string& target) {
    const std::string xml = "<Root><Properties><Property name=\"HarmonyTargetRemote\">" + target +
                            "</Property></Properties></Root>";
    return ConfigDocument::fromXml(xml, "export");
}

} // namespace

// 650 — семейство без писателя UserXml. Правило 6: нет списка форматов, решение берётся
// по данным семейства, и текст отказа называет целевую модель и писателя (правило 18).
TEST(RemoteExport, TargetFamilyWithoutWriterRefusesTheExport) {
    const auto document = documentWithTarget("650");
    ASSERT_TRUE(document) << document.error().message;

    EXPECT_FALSE(harmony::hasUserXmlWriter(document->targetModel().architecture))
        << "650 — не UserXml-семейство";

    const auto decision = harmony::canWriteTo(*document);
    ASSERT_EQ(decision.verdict, harmony::WriteVerdict::WrongFormat);
    EXPECT_NE(decision.reason.find("650"), std::string::npos) << "названа целевая модель";
    EXPECT_NE(decision.reason.find("UserXml"), std::string::npos) << "назван писатель формата";
    EXPECT_NE(decision.reason.find("no writer"), std::string::npos) << "сказано об отсутствии писателя";

    const auto bytes = document->toEzHex(true);
    ASSERT_FALSE(bytes) << "семейство без писателя не собирает пакет";
    EXPECT_EQ(bytes.error().code, ErrorCode::Unsupported);
    EXPECT_EQ(bytes.error().message, decision.reason);
}

// 900 — UserXml-семейство. Писатель выбирается по данным семейства, байты для пульта не меняются:
// `exportForRemote()` — тот же UserXml-писатель, что `toEzHex(true)`, на каждой фикстуре 900.
TEST(RemoteExport, UserXmlFamilyUsesTheExistingWriterWithoutChangingTheBytes) {
    const std::vector fixtures = {
        std::pair<std::string, std::string>{"fixture", harmony::test::kConfigXml},
        std::pair<std::string, std::string>{"hash", harmony::test::withHash(harmony::test::kConfigXml, "0x12345678")},
        std::pair<std::string, std::string>{"device", harmony::test::replaceIn(
            harmony::test::kConfigXml, "Device", harmony::test::kTvId, "Телевизор", "ТВ")},
    };

    for (const auto& [name, xml] : fixtures) {
        const auto document = harmony::test::openFixture(xml);
        ASSERT_TRUE(harmony::hasUserXmlWriter(document.identity().architecture))
            << name << ": 900 — UserXml-семейство";

        const auto currentBytes = document.toEzHex(true);
        ASSERT_TRUE(currentBytes) << name << ": " << currentBytes.error().message;

        const auto exported = document.exportForRemote();
        ASSERT_TRUE(exported) << name << ": " << exported.error().message;
        EXPECT_TRUE(std::ranges::equal(*currentBytes, *exported))
            << name << ": exportForRemote() использует тот же UserXml-писатель";
    }
}
