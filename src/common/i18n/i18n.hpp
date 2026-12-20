#pragma once

#include <string>
#include <unordered_map>

namespace ivcoop::common::i18n {

class LocaleStore {
public:
    void Set(const std::string& key, const std::string& value);
    std::string Get(const std::string& key) const;
    void Clear();

private:
    std::unordered_map<std::string, std::string> entries_;
};

} // namespace ivcoop::common::i18n
