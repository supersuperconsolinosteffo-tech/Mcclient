#pragma once

#include <utility>
#include "nlohmann/json.hpp"

namespace vespera {

// Keep in-memory installed/profile state unchanged unless the operation reaches its
// durable commit point. Cache artifacts may remain reusable; registration is rolled back.
class JsonStateTransaction {
public:
    explicit JsonStateTransaction(nlohmann::json& target) : target_(target), original_(target) {}
    JsonStateTransaction(const JsonStateTransaction&) = delete;
    JsonStateTransaction& operator=(const JsonStateTransaction&) = delete;
    ~JsonStateTransaction() {
        if (!committed_) target_ = std::move(original_);
    }
    void commit() noexcept { committed_ = true; }

private:
    nlohmann::json& target_;
    nlohmann::json original_;
    bool committed_ = false;
};

} // namespace vespera
