/**
 * @file writePolicyGateTest.cpp
 * @brief W2: `toEzHex(true)` и интерфейс спрашивают `canWriteTo()`. Тест утверждает решение
 *        программы: какой документ можно отправить на пульт и с каким обоснованием отказ.
 *        Профиль оформления на решение не влияет (OD9). Ожидания — поведение после W2
 *        (правило 9, п. 2: этап А).
 */

#include "configFixtures.h"
#include "zipFixtures.h"

#include "harmony/core/configDocument.h"
#include "harmony/core/modelInfo.h"
#include "harmony/core/remoteCatalog.h"
#include "harmony/core/writePolicy.h"

#include <gtest/gtest.h>

#include <string>

using harmony::ConfigDocument;
using harmony::ErrorCode;

namespace {

/// XML-документ с целевой моделью; identity — по умолчанию (15/61), как у нового проекта.
harmony::Result<ConfigDocument> documentWithTarget(const std::string& target) {
    const std::string xml = "<Root><Properties><Property name=\"HarmonyTargetRemote\">" + target +
                            "</Property></Properties></Root>";
    return ConfigDocument::fromXml(xml, "gate");
}

} // namespace

// Документ 900: решение `Allowed` — и `toEzHex(true)` его исполняет.
TEST(WritePolicyGate, AllowedDocumentIsWritten) {
    const ConfigDocument document = harmony::test::configFixture();
    ASSERT_EQ(harmony::canWriteTo(document).verdict, harmony::WriteVerdict::Allowed);

    const auto bytes = document.toEzHex(true);
    ASSERT_TRUE(bytes) << bytes.error().message;
    EXPECT_FALSE(bytes->empty());
}

// Отказ — тот же источник, что и решение: код ошибки Unsupported, текст равен reason из
// canWriteTo(). Проверка не дублирует правила в UI.
TEST(WritePolicyGate, RefusalTextIsTheDecisionReason) {
    const auto check = [](const char* name, const ConfigDocument& document, harmony::WriteVerdict verdict) {
        SCOPED_TRACE(name);
        const auto decision = harmony::canWriteTo(document);
        ASSERT_EQ(decision.verdict, verdict);
        EXPECT_FALSE(decision.reason.empty());

        const auto bytes = document.toEzHex(true);
        ASSERT_FALSE(bytes);
        EXPECT_EQ(bytes.error().code, ErrorCode::Unsupported);
        EXPECT_EQ(bytes.error().message, decision.reason) << "текст отказа — решение ядра";
    };

    // Формат, который на пульт не пишется.
    const auto binary = ConfigDocument::fromEzHex(harmony::test::minimalEzHex(14, 72), "650");
    ASSERT_TRUE(binary) << binary.error().message;
    check("650 binary import", *binary, harmony::WriteVerdict::WrongFormat);

    // Формат пишется, но на этой модели запись не подтверждена.
    const auto xml1000 = ConfigDocument::fromEzHex(harmony::test::zipEzHex(harmony::test::kConfigXml,
                                                                          {.architecture = 15, .skin = 49}), "1000");
    ASSERT_TRUE(xml1000) << xml1000.error().message;
    check("1000 xml", *xml1000, harmony::WriteVerdict::Experimental);

    // Skin документа не принадлежит выбранной модели.
    const auto mismatch = documentWithTarget("1100");
    ASSERT_TRUE(mismatch) << mismatch.error().message;
    check("900 file with target 1100", *mismatch, harmony::WriteVerdict::ModelMismatch);

    // Модель не выбрана.
    const auto unknown = ConfigDocument::fromEzHex(harmony::test::minimalEzHex(14, 999), "без модели");
    ASSERT_TRUE(unknown) << unknown.error().message;
    check("no model", *unknown, harmony::WriteVerdict::UnknownModel);
}

// Узкий механизм D3: разрешение называет одну модель и один прогон. Каталог оно не меняет
// и не отменяет другие правила права записи.
TEST(WritePolicyGate, ExperimentalGrantAllowsOnlyTheNamedModelOfThisRun) {
    // Неподтверждённая модель с писателем XML — 1000 (та же архитектура 15, что у 900).
    const auto xml1000 = ConfigDocument::fromEzHex(harmony::test::zipEzHex(harmony::test::kConfigXml,
                                                                          {.architecture = 15, .skin = 49}), "1000");
    ASSERT_TRUE(xml1000) << xml1000.error().message;

    // Без разрешения — прежнее решение.
    const auto plain = harmony::canWriteTo(*xml1000);
    EXPECT_EQ(plain.verdict, harmony::WriteVerdict::Experimental);

    const auto granted = harmony::canWriteTo(*xml1000, "1000");
    EXPECT_EQ(granted.verdict, harmony::WriteVerdict::ExperimentalGranted);
    EXPECT_NE(granted.reason.find("1000"), std::string::npos) << "в решении названа модель прогона";

    // Гейт пройден: если сборка и останавливается, то на данных, а не на праве записи.
    const auto bytes = xml1000->toEzHex(true, "1000");
    if (!bytes) {
        EXPECT_NE(bytes.error().message, plain.reason) << "отказ по данным, не по решению о праве записи";
    }

    // Разрешение на другую модель этот документ не пишет.
    EXPECT_EQ(harmony::canWriteTo(*xml1000, "900").verdict, harmony::WriteVerdict::Experimental);
    const auto other = xml1000->toEzHex(true, "900");
    ASSERT_FALSE(other);
    EXPECT_EQ(other.error().code, ErrorCode::Unsupported);
    EXPECT_EQ(other.error().message, harmony::canWriteTo(*xml1000, "900").reason)
        << "отказ остаётся решением ядра, cli его не повторяет";

    // Каталог остаётся прежним: решение без разрешения снова Experimental.
    EXPECT_FALSE(harmony::catalogModel("1000")->configWriteTested);
    EXPECT_EQ(harmony::canWriteTo(*xml1000).verdict, harmony::WriteVerdict::Experimental);
}

// Запись на 1100 подтверждена реальными прогонами (08–11.12.2026: запись, перезапуск,
// установка часов, чтение после записи совпало). 1100i — та же плата без радиомодуля
// (решение владельца), RF-часть программа не поддерживает.
TEST(WritePolicyGate, ConfirmedOneThousandSeriesModelsAreWritten) {
    for (const auto& [skin, modelId] : {std::pair{63, "1100"}, std::pair{64, "1100i"}}) {
        const auto document = ConfigDocument::fromEzHex(
            harmony::test::zipEzHex(harmony::test::kConfigXml, {.architecture = 11, .skin = skin}), modelId);
        ASSERT_TRUE(document) << document.error().message;
        EXPECT_EQ(document->targetRemote(), modelId) << skin;
        EXPECT_TRUE(harmony::catalogModel(modelId)->configWriteTested) << modelId;
        EXPECT_EQ(harmony::canWriteTo(*document).verdict, harmony::WriteVerdict::Allowed) << modelId;
    }
    // Skin 62 — вторая идентичность 1100 из каталога.
    const auto second = ConfigDocument::fromEzHex(
        harmony::test::zipEzHex(harmony::test::kConfigXml, {.architecture = 11, .skin = 62}), "1100");
    ASSERT_TRUE(second) << second.error().message;
    EXPECT_EQ(harmony::canWriteTo(*second).verdict, harmony::WriteVerdict::Allowed);
}

TEST(WritePolicyGate, ExperimentalGrantDoesNotBypassOtherRules) {
    // Формат, который на пульт не пишется, разрешением не становится пишущим.
    const auto binary = ConfigDocument::fromEzHex(harmony::test::minimalEzHex(14, 63), "1100");
    ASSERT_TRUE(binary) << binary.error().message;
    EXPECT_EQ(harmony::canWriteTo(*binary, "1100").verdict, harmony::WriteVerdict::WrongFormat);

    // Skin не принадлежит модели — разрешение не отменяет противоречие identity.
    const auto mismatch = documentWithTarget("1100");
    ASSERT_TRUE(mismatch) << mismatch.error().message;
    EXPECT_EQ(harmony::canWriteTo(*mismatch, "1100").verdict, harmony::WriteVerdict::ModelMismatch);

    // Модель не выбрана — правило о модели идёт первым, разрешение его не отменяет.
    const auto unknown = ConfigDocument::fromEzHex(harmony::test::minimalEzHex(14, 999), "без модели");
    ASSERT_TRUE(unknown) << unknown.error().message;
    EXPECT_EQ(harmony::canWriteTo(*unknown, "1100").verdict, harmony::WriteVerdict::UnknownModel);
}

// Диалог выбора модели решает без открытого документа: только каталог.
TEST(WritePolicyGate, ModelDecisionWithoutDocument) {
    EXPECT_EQ(harmony::canWriteTo(harmony::modelInfo("900")).verdict, harmony::WriteVerdict::Allowed);
    EXPECT_EQ(harmony::canWriteTo(harmony::modelInfo("1100")).verdict, harmony::WriteVerdict::Allowed);
    EXPECT_EQ(harmony::canWriteTo(harmony::modelInfo("1100i")).verdict, harmony::WriteVerdict::Allowed);
    EXPECT_EQ(harmony::canWriteTo(harmony::modelInfo("1000")).verdict, harmony::WriteVerdict::Experimental);
    EXPECT_EQ(harmony::canWriteTo(harmony::modelInfo("525")).verdict, harmony::WriteVerdict::Experimental);
    EXPECT_EQ(harmony::canWriteTo(harmony::modelInfo("")).verdict, harmony::WriteVerdict::UnknownModel);
    EXPECT_EQ(harmony::canWriteTo(harmony::modelInfo("no-such")).verdict, harmony::WriteVerdict::UnknownModel);
}
