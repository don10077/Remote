/**
 * @file configDocumentProperties.cpp
 * @brief Свойства <Property> устройств и активностей: чтение и правка (см. propertyCatalog.h).
 *
 * Меняется только значение нужного свойства в модели: остальные, в том числе неизвестные
 * программе, остаются как были. XML — производный вид и правится писателем.
 */

#include "configDocumentImpl.h"
#include "harmony/core/propertyCatalog.h"

#include <charconv>

namespace harmony {

namespace {

/// Список свойств владельца: у устройства, его команд (паузы) или активности.
/// nullptr — такого устройства или активности нет.
std::vector<model::Property>* propertyList(model::RemoteConfig& config, PropertyScope scope,
                                           const std::string& id) {
    if (scope == PropertyScope::Activity) {
        for (auto& activity : config.activities) {
            if (activity.id == id) return &activity.properties;
        }
        return nullptr;
    }
    model::Device* device = config.findDevice(id);
    if (device == nullptr) {
        return nullptr;
    }
    return scope == PropertyScope::DeviceTiming ? &device->timing : &device->properties;
}

/// То же для чтения: nullptr — владельца нет.
const std::vector<model::Property>* propertyList(const model::RemoteConfig& config, PropertyScope scope,
                                                const std::string& id) {
    if (scope == PropertyScope::Activity) {
        for (const auto& activity : config.activities) {
            if (activity.id == id) return &activity.properties;
        }
        return nullptr;
    }
    const model::Device* device = config.findDevice(id);
    if (device == nullptr) {
        return nullptr;
    }
    return scope == PropertyScope::DeviceTiming ? &device->timing : &device->properties;
}

/// Значение свойства по имени; nullptr — свойства нет.
const std::string* findProperty(const std::vector<model::Property>& properties, const std::string& name) {
    for (const auto& [key, value] : properties) {
        if (key == name) return &value;
    }
    return nullptr;
}

/// Задаёт значение свойства; нет свойства — добавляется в конец, как в файле.
void setPropertyValue(std::vector<model::Property>& properties, const std::string& name,
                      const std::string& value) {
    for (auto& [key, current] : properties) {
        if (key == name) {
            current = value;
            return;
        }
    }
    properties.emplace_back(name, value);
}

/// Убирает свойство по имени; нет свойства — ничего не делает.
void removeProperty(std::vector<model::Property>& properties, const std::string& name) {
    std::erase_if(properties, [&](const model::Property& property) { return property.first == name; });
}

/// Значение подходит описанию свойства.
Result<void> checkValue(const PropertyInfo& info, std::string_view value) {
    if (info.readOnly) {
        return makeError(ErrorCode::Unsupported, "the property %1 is set by the remote itself",
                         {std::string(info.name)});
    }
    if (info.type == PropertyInfo::Type::Int) {
        int number = 0;
        const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), number);
        if (ec != std::errc{} || end != value.data() + value.size() || number < info.min || number > info.max) {
            return makeError(ErrorCode::Format, "the property %1 must be a number from %2 to %3",
                             {std::string(info.name), std::to_string(info.min), std::to_string(info.max)});
        }
    }
    return {};
}

} // namespace

std::vector<std::pair<std::string, std::string>> ConfigDocument::properties(PropertyScope scope,
                                                                             const std::string& id) const {
    const model::RemoteConfig& config = impl_->model;
    const std::vector<model::Property>* list = propertyList(config, scope, id);
    return list == nullptr ? std::vector<model::Property>{} : *list;
}

Result<void> ConfigDocument::setProperty(PropertyScope scope, const std::string& id, const std::string& name,
                                         const std::string& value) {
    if (name.empty()) {
        return makeError(ErrorCode::Format, "the property must have a name");
    }
    const PropertyInfo* info = findProperty(scope, name);
    if (info != nullptr && !value.empty()) {
        if (auto checked = checkValue(*info, value); !checked) {
            return checked;
        }
    }
    const std::string stored = formatPropertyValue(scope, name, value);
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& config) -> Result<void> {
        std::vector<model::Property>* list = propertyList(config, scope, id);
        if (list == nullptr) {
            return makeError(ErrorCode::NotFound, "no device or activity %1", {id});
        }
        if (value.empty()) {
            removeProperty(*list, name);
            return {};
        }
        if (const std::string* current = findProperty(*list, name); current != nullptr && *current == stored) {
            return {}; // не меняется — модель и текст остаются прежними
        }
        setPropertyValue(*list, name, stored);
        return {};
    });
}

} // namespace harmony
