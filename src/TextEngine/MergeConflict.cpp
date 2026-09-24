#include "MergeConflict.hpp"

static const std::string_view kOursMarker   = "<<<<<<< ";
static const std::string_view kBaseMarker   = "||||||| ";
static const std::string_view kSepMarker    = "=======";
static const std::string_view kTheirsMarker = ">>>>>>> ";

// git also allows a bare "<<<<<<<"/">>>>>>>" with nothing after it (rare, but
// valid when the ref name would otherwise be empty); treat that as a marker
// with an empty label too.
static bool StartsWithMarker(std::string_view line, std::string_view marker)
{
  std::string_view bare = marker.substr(0, marker.size() - 1); // drop the trailing space
  return line.starts_with(marker) || line == bare;
}

static std::string LabelAfter(std::string_view line, std::string_view marker)
{
  if (line.starts_with(marker)) return std::string(line.substr(marker.size()));
  return "";
}

auto DetectConflictBlocks(const Buffer &buf) -> std::vector<ConflictBlock>
{
  std::vector<ConflictBlock> blocks;
  I32 n = (I32)buf.lines.size();

  enum class State { SEEK_START, SEEK_SEP, SEEK_THEIRS_MARKER };
  State state = State::SEEK_START;
  ConflictBlock cur{};

  for (I32 l = 0; l < n; l++) {
    std::string_view text = buf.lines[l].data;

    if (StartsWithMarker(text, kOursMarker)) {
      // A fresh "<<<<<<<" always (re)starts a block, discarding whatever
      // incomplete block was being scanned — a real conflict never nests,
      // so this only fires on malformed input and picking the newest
      // marker is the least surprising recovery.
      cur = ConflictBlock{};
      cur.start_line = l;
      cur.ours_label = LabelAfter(text, kOursMarker);
      state = State::SEEK_SEP;
      continue;
    }

    // diff3 style (merge.conflictStyle=diff3) inserts the common ancestor's
    // text between "ours" and "=======", introduced by its own "|||||||"
    // marker. Only the first one counts — a stray look-alike line inside
    // the base content itself shouldn't be mistaken for it.
    if (state == State::SEEK_SEP && cur.base_marker_line < 0 && StartsWithMarker(text, kBaseMarker)) {
      cur.base_marker_line = l;
      continue;
    }

    if (state == State::SEEK_SEP && text == kSepMarker) {
      cur.sep_line = l;
      state = State::SEEK_THEIRS_MARKER;
      continue;
    }

    if (state == State::SEEK_THEIRS_MARKER && StartsWithMarker(text, kTheirsMarker)) {
      cur.end_line = l;
      cur.theirs_label = LabelAfter(text, kTheirsMarker);
      blocks.push_back(cur);
      state = State::SEEK_START;
      continue;
    }
  }

  return blocks;
}
