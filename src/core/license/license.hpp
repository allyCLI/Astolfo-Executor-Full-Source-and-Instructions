#pragma once

#include <string>

namespace License
{
// Validates the DPAPI-protected %LOCALAPPDATA%\Astolfo\license.bin against the Athaya license API.
// The key is bound to the machine's device id (the same value gethwid()
// returns), so a copied key or module does not work on another PC.
// Returns false and fills `reason` when the module must refuse to start.
bool Check(std::string& reason);
} // namespace License
