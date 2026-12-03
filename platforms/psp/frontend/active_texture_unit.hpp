#pragma once

#include <optional>

namespace mhf::psp {

// The backend owns the context and routes every active-unit change through select().
class ActiveTextureUnit {
public:
    template <class Activate>
    void select(unsigned unit, Activate activate) {
        if (current_ == unit) return;
        activate(unit);
        current_ = unit;
    }

private:
    std::optional<unsigned> current_;
};

} // namespace mhf::psp
