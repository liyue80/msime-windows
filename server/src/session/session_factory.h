#pragma once

#include "input_session.h"
#include <memory>
#include <string>

std::shared_ptr<IInputSession> CreateInputSessionFromConfig();
