#include "common/i18n/i18n.hpp"

namespace ivcoop::common::i18n {

void LocaleStore::Set(const std::string& key, const std::string& value) {
    entries_[key] = value;
}

std::string LocaleStore::Get(const std::string& key) const {
    const auto it = entries_.find(key);
    return it == entries_.end() ? key : it->second;
}

void LocaleStore::Clear() {
    entries_.clear();
}

} // namespace ivcoop::common::i18n
