#pragma once

#include "../../common/radio_protocol.hpp"

namespace Wireless {
void Begin();
bool Active();
void Publish(const Radio::Frame& frame);
}
