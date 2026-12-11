#pragma once
// On-screen controls for the mobile build, and the pack bar's geometry.
//
// Every number is a fraction of the screen so the game (which draws them) and the platform (which
// hit-tests them) read the same table and can never drift apart: x and y are fractions of the width
// and height with the origin at the top left, r is a fraction of the height.
//
// Desktop never includes this: its layout and its keys are untouched.
namespace mobileui {

struct Circle { float x, y, r; };

// the movement stick, bottom left, with a fixed centre
static const Circle stick = { 0.150f, 0.720f, 0.150f };

// every button on the glass. "toggle" ones latch on a tap (run, zoom), the rest act while held or on
// the tap itself.
enum Action {
  A_USE = 1, A_THROW, A_JUMP, A_CROUCH, A_RUN, A_ZOOM, A_LIGHT, A_MAP, A_PAUSE, A_PEEK_L, A_PEEK_R, A_INV
};
struct Btn { int action; float x, y, r; const char* label; bool toggle; };
static const Btn buttons[] = {
  { A_USE,    0.885f, 0.745f, 0.100f, "USE",   false },
  { A_JUMP,   0.755f, 0.775f, 0.058f, "JUMP",  false },
  { A_THROW,  0.755f, 0.905f, 0.062f, "THROW", false },
  { A_LIGHT,  0.965f, 0.555f, 0.058f, "LIGHT", false },
  { A_MAP,    0.865f, 0.560f, 0.050f, "MAP",   false },
  { A_ZOOM,   0.965f, 0.415f, 0.048f, "ZOOM",  true  },
  { A_PAUSE,  0.965f, 0.090f, 0.045f, "II",    false },
  { A_INV,    0.640f, 0.880f, 0.048f, "INV",   false },
  { A_RUN,    0.048f, 0.520f, 0.050f, "RUN",   true  },
  { A_CROUCH, 0.170f, 0.520f, 0.050f, "CRCH",  false },
  { A_PEEK_L, 0.045f, 0.640f, 0.042f, "<",     false },
  { A_PEEK_R, 0.250f, 0.640f, 0.042f, ">",     false },
};
static const int buttonCount = (int)(sizeof(buttons) / sizeof(buttons[0]));

// the pack bar: four slots, centred along the bottom edge
static const float packSlot   = 0.056f;   // slot edge, fraction of the width
static const float packGap    = 0.006f;   // gap between slots, fraction of the width
static const float packBottom = 0.045f;   // gap under the bar, fraction of the height

static inline float packWidth(){ return 4.0f * packSlot + 3.0f * packGap; }
static inline float packLeft(){ return 0.5f - packWidth() * 0.5f; }

// ---------------------------------------------------------------- the live layout
// The table above is what the game ships with. The live copy below is what is drawn and hit-tested:
// slot 0 is the movement stick, slots 1..buttonCount are the buttons in table order. The layout
// editor writes into it, the settings file stores it, and both the game and the platform read it, so
// a moved button is drawn exactly where a finger finds it.
static const int slotCount = buttonCount + 1;

struct Layout {
  float x[slotCount], y[slotCount], r[slotCount];
};

static inline int slotOfAction(int a){
  for(int i = 0; i < buttonCount; i++) if(buttons[i].action == a) return i + 1;
  return -1;
}

static inline Layout defaultLayout(){
  Layout L;
  L.x[0] = stick.x; L.y[0] = stick.y; L.r[0] = stick.r;
  for(int i = 0; i < buttonCount; i++){
    L.x[i + 1] = buttons[i].x; L.y[i + 1] = buttons[i].y; L.r[i + 1] = buttons[i].r;
  }
  return L;
}

// the one table everything reads
inline Layout& live(){
  static Layout L = defaultLayout();
  return L;
}

// the edges he cannot cross. The centre stays inside this box, so a control can never be parked off
// the glass or under the system bar, and it never shrinks below what the smallest shipped one is.
static const float keepX0 = 0.03f, keepX1 = 0.97f, keepY0 = 0.06f, keepY1 = 0.94f;
static const float minR = 0.040f, minScale = 0.70f, maxScale = 1.60f;

static inline float minRFor(int slot){
  float m = (slot == 0 ? stick.r : buttons[slot - 1].r) * minScale;
  return m < minR ? minR : m;
}
static inline float maxRFor(int slot){
  return (slot == 0 ? stick.r : buttons[slot - 1].r) * maxScale;
}

static inline void sanitiseSlot(Layout& L, int i){
  if(L.x[i] < keepX0) L.x[i] = keepX0;
  if(L.x[i] > keepX1) L.x[i] = keepX1;
  if(L.y[i] < keepY0) L.y[i] = keepY0;
  if(L.y[i] > keepY1) L.y[i] = keepY1;
  if(!(L.r[i] >= minRFor(i))) L.r[i] = minRFor(i);      // also catches a NaN from a hand-edited file
  if(L.r[i] > maxRFor(i)) L.r[i] = maxRFor(i);
}
static inline void sanitise(Layout& L){
  for(int i = 0; i < slotCount; i++) sanitiseSlot(L, i);
}

}  // namespace mobileui
