#include "TermColor.hpp"
#include "Doctor/Doctor.hpp"


auto TermColor::FromColorCode(int cc) -> TermColor
{
  bool is_bright = false;
  bool is_background = false;
  Kind kind;

  switch (cc / 10) {
  case 3: break; 
  case 4: is_background = true; break;
  case 9: is_bright = true; break; 
  case 10: is_bright = true; is_background = true; break; 
  default: return {};
  }

  /* same order */
  kind = Kind(cc%10+1);
  if (int(kind) > 8) {
    Doctor::LogWarning("Invalid term color: %d\n", cc);
    return {};
  }

  return {
    .is_background = is_background,
    .is_bright = is_bright,
    .kind = kind,
  };
}
