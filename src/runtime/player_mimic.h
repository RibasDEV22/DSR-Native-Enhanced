#pragma once

namespace dsr {
struct Runtime;
namespace player_reader { struct MimicSource; }

namespace player_mimic {
void Install(Runtime& runtime);
void SetWanted(bool wanted);
void SetFollow(bool enabled);
void SubmitLocal(const player_reader::MimicSource& source);
const char* Status();
}
}
