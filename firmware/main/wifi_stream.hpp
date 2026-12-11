#pragma once

#include "../../common/radio_lan.hpp"

namespace WifiStream {
std::optional<Radio::Endpoint> Open(std::uint32_t address);
void Close();
void Poll();
void Send(const Radio::Frame& frame);
bool Active();
}
