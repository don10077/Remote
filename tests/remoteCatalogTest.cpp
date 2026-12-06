/**
 * @file remoteCatalogTest.cpp
 * @brief Каталог моделей: поиск по skin, семейство прошивки, уникальность и связь с профилями.
 */

#include "harmony/core/remoteCatalog.h"
#include "harmony/core/remoteProfile.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <set>
#include <string>
#include <string_view>

using namespace harmony;

TEST(RemoteCatalog, FindsModelBySkin) {
    const auto* model = catalogModelBySkin(61);
    ASSERT_NE(model, nullptr);
    EXPECT_EQ(model->id, "900");

    ASSERT_NE(catalogModelBySkin(72), nullptr);
    EXPECT_EQ(catalogModelBySkin(72)->id, "650");

    for (const int skin : {62, 63}) {
        ASSERT_NE(catalogModelBySkin(skin), nullptr) << skin;
        EXPECT_EQ(catalogModelBySkin(skin)->id, "1100") << skin;
    }

    EXPECT_EQ(catalogModelBySkin(9999), nullptr);
}

// Строка, которой программа называет конфигурацию хаба (I5): файл хаба не несёт аппаратного id,
// поэтому имя берётся из каталога, а не из ветки кода. Строка одна — иначе выбор был бы скрыт.
TEST(RemoteCatalog, HubModelIsOneCatalogRow) {
    const auto* hub = hubModel();
    ASSERT_NE(hub, nullptr);
    EXPECT_EQ(hub->link, LinkKind::Hub);
    EXPECT_TRUE(hub->hubDefault);
    std::size_t marked = 0;
    for (const auto& model : remoteCatalog()) {
        if (model.hubDefault) {
            ++marked;
            EXPECT_EQ(&model, hub);
        }
    }
    EXPECT_EQ(marked, 1U) << "строка хаба должна быть одна";
}

// Красное на этапе А: правило «модель с суффиксом i — нет» (владелец, 24.11) доходит до
// настоящего пульта только через skin, потому что пульт отвечает skin, а не именем. Skin 64
// справочник skins Logitech называет «Harmony 1100i» (reference/remotes/README.md строка 144),
// поэтому он должен отвечать строке `1100i`. До этого он отвечал строке `1100`, а строка `1100i`
// стояла без skins, то есть правило про i не могло сработать ни для одного устройства.
TEST(RemoteCatalog, Skin64AnswersTheIModel) {
    const auto* model = catalogModelBySkin(64);
    ASSERT_NE(model, nullptr);
    EXPECT_EQ(model->id, "1100i");
    EXPECT_FALSE(model->supportsExtender) << "skin 64 — правило про i, а не ответ источника";

    // Следствие переноса, названное: ответы для skin 64 — значения строки `1100i`, а она говорит,
    // что модель этого ряда никогда не читалась (`support/14-ЧТО-НЕ-ХВАТАЕТ.md` строка 46).
    EXPECT_FALSE(model->readable) << "read — значение строки";
}

// Красное на этапе А: каталог — список моделей пультов. Skin 24 пультом не является:
// справочник skins Logitech называет skins 20 и 24 «RF Wireless Extender», то есть
// приёмник, а не пульт (`reference/remotes/README.md`, строки 115 и 117), и
// `reference/architectures/harmony-890-895/misc.md` прямо говорит, что это не пульты.
// Строки каталога для skins 20 и 24 убираются, поэтому модель по ним не отвечает.
TEST(RemoteCatalog, ExtenderSkinIsNotARemoteModel) {
    for (const int skin : {20, 24}) {
        EXPECT_EQ(catalogModelBySkin(skin), nullptr) << skin;
    }
}

// Красное на этапе А: ответ «может ли модель иметь модуль Z-Wave» — поле строки каталога
// (правило 8), а не имя модели в коде. Строки решения владельца 24.11: 890, 895, 890 Pro,
// 1000, 1100. Отрицательное для 1000i — из источника: клиент Logitech относит skin 52
// (Harmony 1000i, Australia) к `Cognac.NoZwave` (`reference/architectures/README.md`
// строка 100, `tests/logitech/test_host_client.py:1300`).
// Разные ответы для `1100` и `1100i` — это проверка, что ответ берётся из строки каталога,
// а не из суффикса имени: `normalizedModelId` приводит их к одному значению.
TEST(RemoteCatalog, ExtenderSupportIsARowField) {
    for (const char* id : {"890", "895", "890-pro", "1000", "1100"}) {
        const auto* model = catalogModel(id);
        ASSERT_NE(model, nullptr) << id;
        EXPECT_TRUE(model->supportsExtender) << id;
    }
    EXPECT_FALSE(catalogModel("1000i")->supportsExtender) << "skin 52 — Cognac.NoZwave";
    EXPECT_FALSE(catalogModel("1100i")->supportsExtender) << "модель с суффиксом i (24.11)";
    // Ответ даёт строка каталога, а не имя: `1100` и `1100i` — две строки, и ответы у них
    // разные. Если бы решение читалось из суффикса имени, тест не мог бы их различить.
    EXPECT_NE(catalogModel("1100i"), catalogModel("1100"));
}

TEST(RemoteCatalog, ReadableModelsHaveArchitecture) {
    for (const auto& model : remoteCatalog()) {
        if (!model.readable) {
            continue;
        }
        EXPECT_NE(model.architecture, 0) << model.id;
    }
}

TEST(RemoteCatalog, SkinsAndIdsAreUnique) {
    std::set<std::string_view> ids;
    std::set<int> skins;
    for (const auto& model : remoteCatalog()) {
        EXPECT_TRUE(ids.insert(model.id).second) << model.id;
        for (const int skin : model.skins) {
            EXPECT_TRUE(skins.insert(skin).second) << model.id << ": " << skin;
        }
    }
}

TEST(RemoteCatalog, NormalizesIdCase) {
    EXPECT_EQ(normalizedModelId("1100I"), "1100i");
    EXPECT_EQ(normalizedModelId("900"), "900");
    EXPECT_EQ(normalizedModelId("Harmony-ONE"), "harmony-one");
}

TEST(RemoteCatalog, BuiltinProfilesHaveCatalogModels) {
    for (const auto& profile : bundledRemoteProfiles) {
        EXPECT_NE(catalogModel(profile.id), nullptr) << profile.id;
    }
}

// U1: модели по умолчанию нет — функции `defaultRemoteId()` и `defaultRemoteProfile()` удалены
// в U2, поэтому тест проверял то, чего больше нет. Решения U2 проверяются в
// `tests/noDefaultModelTest.cpp`; порядок списка моделей проверяет `modelIds()` —
// RemoteResourcesTest.ModelListIsOrderedById.

TEST(RemoteCatalog, MissingArchitectureMeansUnknown) {
    const RemoteModel unknown{};
    EXPECT_EQ(unknown.architecture, 0);
    EXPECT_EQ(unknown.link, LinkKind::None);
    EXPECT_FALSE(unknown.readable);
    EXPECT_FALSE(unknown.rawRestore);
    EXPECT_FALSE(unknown.configWriteTested);
}

// U10 п. 1: общий текст про связь называет модели каталога с этим способом связи, а не
// список имён, написанный в коде. Красное на этапе А: на заглушке список пуст.
TEST(RemoteCatalog, ModelListForGeneralTextComesFromCatalogRows) {
    const auto usbNet = catalogModelIdsWithLink(LinkKind::UsbNet);
    ASSERT_FALSE(usbNet.empty()) << "текст про USB-сеть должен называть модели каталога";

    // Каждое имя — строка каталога с этим способом связи, в порядке каталога.
    std::vector<std::string_view> expected;
    for (const auto& model : remoteCatalog())
        if (model.link == LinkKind::UsbNet) expected.push_back(model.id);
    EXPECT_EQ(usbNet, expected);

    // Файл пользователя список не меняет (W3): модель вне каталога со значением
    // `connection.driver == usb-net` в общем тексте про связь не называется.
    const auto saved = remoteProfiles;
    remoteProfiles.push_back({"my-remote", "My remote", "", "usb-net"});
    EXPECT_EQ(catalogModelIdsWithLink(LinkKind::UsbNet), expected);
    remoteProfiles = saved;
}

TEST(RemoteCatalog, DisplayNameComesFromCatalogThenProfile) {
    EXPECT_EQ(modelDisplayName("525"), "Harmony 525");
    EXPECT_EQ(modelDisplayName("900"), "Harmony 900");
    EXPECT_EQ(modelDisplayName(""), "");
    EXPECT_EQ(modelDisplayName("no-such"), "no-such");

    const auto saved = remoteProfiles;
    remoteProfiles.clear();
    EXPECT_EQ(modelDisplayName("900"), "Harmony 900");
    remoteProfiles.push_back({"900", "Profile name must not replace catalog name", "", ""});
    EXPECT_EQ(modelDisplayName("900"), "Harmony 900");
    remoteProfiles.push_back({"my-remote", "My remote", "", ""});
    EXPECT_EQ(modelDisplayName("my-remote"), "My remote");
    remoteProfiles = saved;
}

// Решено владельцем 22.11: способ подключения берётся из profile.json модели, если поле задано;
// если поля нет — из каталога. Право записи при этом решает каталог (OD9, W2).
TEST(RemoteCatalog, ConnectionFollowsFileWhenTheFieldIsSet) {
    // Без поля в файле — каталог.
    EXPECT_EQ(modelLink("900"), LinkKind::UsbNet);
    EXPECT_EQ(modelLink("1000"), LinkKind::UsbNet);
    EXPECT_EQ(modelLink("xbox360"), LinkKind::UsbNet);
    EXPECT_EQ(modelLink("650"), LinkKind::UsbHid);
    EXPECT_EQ(modelLink("525"), LinkKind::UsbHid);
    EXPECT_EQ(modelLink("touch"), LinkKind::Mh);
    EXPECT_EQ(modelLink("home-hub"), LinkKind::Hub);
    EXPECT_EQ(modelLink("no-such"), LinkKind::None);

    EXPECT_TRUE(usesUsbNet("1000")) << "каталог знает 1000 без профиля";
    EXPECT_FALSE(usesUsbNet("650"));
    EXPECT_FALSE(usesUsbNet("touch"));
    EXPECT_FALSE(usesUsbNet("no-such"));

    const auto saved = remoteProfiles;
    // Значение профиля того же id: remoteProfile() берёт первую запись, поэтому менять нужно её.
    const auto setDriver = [](const std::string& id, const std::string& value) {
        for (auto& profile : remoteProfiles)
            if (profile.id == id) profile.driver = value;
    };

    // Своя модель вне каталога: каталог её не знает, работает значение из profile.json.
    remoteProfiles.push_back({"my-remote", "My remote", "", "usb-net"});
    EXPECT_EQ(modelLink("my-remote"), LinkKind::UsbNet);
    EXPECT_TRUE(usesUsbNet("my-remote"));

    // Для модели каталога заданное значение важнее каталога.
    setDriver("650", "usb-net");
    EXPECT_EQ(modelLink("650"), LinkKind::UsbNet);
    EXPECT_TRUE(usesUsbNet("650"));
    // Неизвестное имя значения не даёт: остаётся каталог.
    setDriver("650", "unknown-driver");
    EXPECT_EQ(modelLink("650"), LinkKind::UsbHid);
    // `none` в файле — тоже решение пользователя: связи нет.
    setDriver("650", "none");
    EXPECT_EQ(modelLink("650"), LinkKind::None);

    // Значение «hub» из файла для модели, которой в каталоге нет.
    remoteProfiles.push_back({"my-hub", "My hub", "", "hub"});
    EXPECT_EQ(modelLink("my-hub"), LinkKind::Hub);
    remoteProfiles = saved;
}

// Строка каталога с числом устройств обязана называть источник (правило 9): заявка страницы
// Logitech, manual или решение программы. Модель без числа не проверяется — программа не
// подставляет общее число там, где источника нет.
TEST(RemoteCatalog, DeviceNumbersNameTheirSource) {
    for (const auto& model : remoteCatalog()) {
        if (model.maxDevices == 0) {
            EXPECT_TRUE(model.maxDevicesSource.empty()) << model.id;
            continue;
        }
        EXPECT_TRUE(std::ranges::find(kMaxDevicesSources, model.maxDevicesSource)
                    != kMaxDevicesSources.end()) << model.id;
    }

    // Числа моделей, на которые пишем, — из таблицы владельца 27.11.2026 (страницы Logitech).
    EXPECT_EQ(catalogModel("900")->maxDevices, 15);
    EXPECT_EQ(catalogModel("1000")->maxDevices, 15);
    EXPECT_EQ(catalogModel("1100")->maxDevices, 15);
    EXPECT_EQ(catalogModel("1100")->maxDevicesSource, kProductTableSource)
        << "число остаётся заявкой страницы, а не свойством формата";
    // Число другой модели из той же таблицы: 720 — 12.
    EXPECT_EQ(catalogModel("720")->maxDevices, 12);
    // Строка без источника остаётся без числа.
    EXPECT_EQ(catalogModel("harman-kardon-tc-30")->maxDevices, 0);
}

// Предел команд на устройство тоже обязана называть строка каталога (правило 9). Число 87
// замерено на 1100 (press-индекс 172 играет / 174 молчит, 06.12); 1100i — тот же аппарат без
// радиомодуля, ИК-подсистема идентична. 1000/1000i — другая архитектура и не замерялись: предел
// перенесён с 1100 решением владельца, источник «not verified on this model». Модель без числа
// не проверяется.
TEST(RemoteCatalog, CommandLimitNumbersNameTheirSource) {
    for (const auto& model : remoteCatalog()) {
        if (model.maxCommandsPerDevice == 0) {
            EXPECT_TRUE(model.maxCommandsPerDeviceSource.empty()) << model.id;
            continue;
        }
        EXPECT_TRUE(std::ranges::find(kMaxDevicesSources, model.maxCommandsPerDeviceSource)
                    != kMaxDevicesSources.end()) << model.id;
    }

    EXPECT_EQ(catalogModel("1100")->maxCommandsPerDevice, 87);
    EXPECT_EQ(catalogModel("1100")->maxCommandsPerDeviceSource, kMeasuredOnRemoteSource);
    EXPECT_EQ(catalogModel("1100i")->maxCommandsPerDevice, 87);
    EXPECT_EQ(catalogModel("1100i")->maxCommandsPerDeviceSource, kMeasuredOnRemoteSource)
        << "1100i — тот же 1100 без радиомодуля: ИК-подсистема идентична";
    EXPECT_EQ(catalogModel("1000")->maxCommandsPerDevice, 87);
    EXPECT_EQ(catalogModel("1000")->maxCommandsPerDeviceSource, kNotVerifiedSource)
        << "1000 — arch 15, не замерялся: предел перенесён с 1100";
    // 900 — не 1000-я серия: предела команд нет.
    EXPECT_EQ(catalogModel("900")->maxCommandsPerDevice, 0);
}

// Шаг `V6e` (решение владельца 28.11): интерфейс плитки одинаков у моделей одной группы вида,
// отличаются только палитра. Ответ — поле строки каталога: в коде нет ни списка моделей, ни
// условия по id модели.
TEST(RemoteCatalog, ViewGroupIsARowField) {
    EXPECT_EQ(viewGroup("900")->name, "one");
    EXPECT_EQ(viewGroup("one")->name, "one");

    EXPECT_EQ(viewGroup("600")->name, "600");
    EXPECT_EQ(viewGroup("650")->name, "600");
    EXPECT_EQ(viewGroup("665")->name, "600");
    EXPECT_EQ(viewGroup("700")->name, "600");

    EXPECT_EQ(viewGroup("1000")->name, "1000");
    EXPECT_EQ(viewGroup("1000i")->name, "1000");
    EXPECT_EQ(viewGroup("1100")->name, "1000");
    EXPECT_EQ(viewGroup("1100i")->name, "1000");

    // Модели вне групп: ответа нет, работает встроенный дефолт схемы.
    EXPECT_EQ(viewGroup("525"), nullptr);
    EXPECT_EQ(viewGroup("unknown-model"), nullptr);
}

// Числа группы называют источник (правило 9): измеренное на настоящем пульте и решение
// программы — разные источники, и для 1000-серии измерений в источниках нет.
TEST(RemoteCatalog, ViewGroupNumbersNameTheirSource) {
    const auto* one = viewGroup("one");
    ASSERT_NE(one, nullptr);
    EXPECT_EQ(one->source, kMeasuredOnRemoteSource);
    EXPECT_DOUBLE_EQ(one->iconSize, 0.96);      // значок 48 px в строке 50 px
    EXPECT_DOUBLE_EQ(one->textRatio, 0.30);     // шрифт строк 15 px в строке 50 px
    EXPECT_EQ(one->content, "icon-text");
    EXPECT_EQ(one->iconPosition, "left");
    EXPECT_EQ(one->textLines, 1);
    EXPECT_EQ(one->textAlign, "left");

    const auto* sixty = viewGroup("600");
    ASSERT_NE(sixty, nullptr);
    EXPECT_EQ(sixty->source, kMeasuredOnRemoteSource);
    // На 650 значков устройств и активностей нет вовсе, поэтому значения значка у группы нет.
    EXPECT_EQ(sixty->content, "text");
    EXPECT_DOUBLE_EQ(sixty->iconSize, 0.0);
    EXPECT_DOUBLE_EQ(sixty->textRatio, 0.25);

    const auto* thousand = viewGroup("1000");
    ASSERT_NE(thousand, nullptr);
    EXPECT_EQ(thousand->source, kProgramDecisionSource) << "для 1000-серии измерений нет";
}
