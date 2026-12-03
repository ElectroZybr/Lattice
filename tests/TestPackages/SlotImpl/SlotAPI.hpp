#pragma once

namespace LatticeTest {

struct TestSlotAPI {
    virtual ~TestSlotAPI() = default;
    virtual int value() const = 0;
};

} // namespace LatticeTest
