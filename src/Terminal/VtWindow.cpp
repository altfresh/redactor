#include "VtWindow.hpp"
#include "Basics/Defines.hpp"
#include "Doctor/Doctor.hpp"
#include <cassert>

static
void _VtTrimLine(VtWindow &self)
{
  self.screen.erase(self.screen.begin(), self.screen.begin()+self.screen_size.x);
  self.screen.resize(self.screen_size.x*self.screen_size.y);
}

static
void _VtSetCell(VtWindow &self, Vector2i cursor, VtWindow::Cell cell)
{
  assert(cursor.y < self.screen_size.y);

  if (cursor.x < self.screen_size.x) {
    self.screen[cursor.x+cursor.y*self.screen_size.x] = cell;
  }
}

static
void _VtReset(VtWindow &self)
{
  self.state = {};
  self.feed.clear();
}

static
void _VtFlush(VtWindow &self)
{
  for (auto byte : self.feed) {
    if (byte == '\n') {
      self.cursor.x = 0;
      self.cursor.y++;
      if (self.cursor.y == self.screen_size.y) {
        _VtTrimLine(self);
        self.cursor.y--;
      }
    } else if (byte == '\r') {
      self.cursor.x = 0;
    } else if (byte == '\t') {
      self.cursor.x = Mem::AlignUp(self.cursor.x, 8);
    } else {
      _VtSetCell(self, self.cursor, {byte});
      self.cursor.x += 1;
    } 
  }
  
  _VtReset(self);
}

static
void _VtClearScreen(VtWindow &self)
{
  for (auto &c : self.screen) {
    c = {};
  }
  self.cursor = {0, 0};
}

static
void _VtFeed(VtWindow &self, U8 byte)
{
  self.feed.push_back(byte);

  switch (self.state.kind) {
  case VtState::Kind::IDLE:
    if (byte == '\x1b') {
      self.state.kind = VtState::Kind::ESCAPE;
    } else {
      _VtFlush(self);
    }
    break;
  case VtState::Kind::ESCAPE:
    if (byte == '[') {
      self.state.kind = VtState::Kind::CSI;
    } else if (byte == ']') { 
      self.state.kind = VtState::Kind::OSC;
    } else {
      _VtFlush(self);
    }
    break;
  case VtState::Kind::OSC:
    if (byte=='\x07') {
      _VtReset(self);
    } else if (byte=='0') {
      self.state.kind = VtState::Kind::OSC_SET_TITLE_0;
    }
    break;
  case VtState::Kind::OSC_SET_TITLE_0:
    if (byte=='\x07') {
      _VtReset(self);
    } else if (byte==';') {
      self.title = "";
      self.state.kind = VtState::Kind::OSC_SET_TITLE_1;
    }
    break;
  case VtState::Kind::OSC_SET_TITLE_1:
    if (byte=='\x07') {
      _VtReset(self);
    } else {
      self.title += byte;
    }
    break;
  case VtState::Kind::CSI:
    if (byte>='0' && byte<='9') {
      if (self.state.second_num) {
        self.state.m *= 10;
        self.state.m += byte-'0';
      } else {
        self.state.n *= 10;
        self.state.n += byte-'0';
      }
    } else if (byte == ';' && !self.state.second_num) {
      self.state.second_num = true;
    } else if (byte == '?') {
      /* TODO: there's gotta be a better way of doing this */
      self.state.n = 0;
      self.state.m = 0;
      self.state.second_num = false;
      self.state.kind = VtState::Kind::CSI_Q;
    } else if (byte == 'J') { /* erase display */ 
      if (self.state.n == 2) {
        _VtClearScreen(self);
      } else {
        Doctor::LogWarning("VtWindow: Unhandled CSI %d J", (int)self.state.n);  
      }
      _VtReset(self);
    } else if (byte == 'X') { /* erase rightward */
      if (self.state.n == 0) self.state.n = 1;
      for (I64 i=0; i<self.state.n; i++) {
        _VtSetCell(self, {self.cursor.x+i, self.cursor.y}, {});
      }
      _VtReset(self);
    } else if (byte == 'H') { /* set cursor position */
      if (self.state.n == 0) self.state.n = 1;
      if (self.state.m == 0) self.state.m = 1;
      self.state.n -= 1;
      self.state.m -= 1;
      if (self.state.n > self.screen_size.y-1) self.state.n = self.screen_size.y-1;
      if (self.state.m > self.screen_size.x-1) self.state.m = self.screen_size.x-1;

      Doctor::LogInfo("VtWindow: set cursor position: %d %d", self.state.n, self.state.m);

      self.cursor = {self.state.n, self.state.m};
      _VtReset(self);
    } else if (byte == 'm') { /* style */
      /* TODO: ckolor isn't handled yet */
      _VtReset(self);
    } else {
      _VtFlush(self);
    }
    break;
  case VtState::Kind::CSI_Q:
    if (byte>='0' && byte<='9') {
      if (self.state.second_num) {
        self.state.m *= 10;
        self.state.m += byte-'0';
      } else {
        self.state.n *= 10;
        self.state.n += byte-'0';
      }
    } else if (byte == ';' && !self.state.second_num) {
      self.state.second_num = true;
    } else if (byte == 'h') {
      if (self.state.n == 25) { /* CSI ? 25 h = show cursor */
        self.show_cursor = true;
      }
      _VtReset(self);
    } else if (byte == 'l') {
      if (self.state.n == 25) { /* CSI ? 25 l = hide cursor */
        self.show_cursor = false;
      }
      _VtReset(self);
    } else {
      _VtFlush(self);
    }
    break;
  }
}

VtWindow::VtWindow(I16 width, I16 height)
{
  Doctor::LogInfo("Creating VtWindow: %dx%d", (int)width, (int)height);
  this->screen_size = {width, height};
  this->screen.resize(width*height);
}

auto VtWindow::Write(std::span<U8> bytes) -> void
{
  for (auto byte : bytes) {
    _VtFeed(*this, byte);
  }
}

