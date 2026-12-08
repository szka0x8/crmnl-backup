#pragma once
#include <string>
#include <vector>

struct ImFont;
struct ImDrawList;

namespace crmnl::ui
{
    // called by the overlay once imgui is up
    void load_style();

    // size of the font for drawing text with an explicit size
    float font_px(ImFont* f);
    // fonts for scripts: a file path or the name of a font in the windows fonts folder ("tahoma", "verdana"). the id
    // is valid right away, the font itself shows up on the next frame. 0 when the file does not exist
    int font_load(const char* path, float px, bool crisp);
    ImFont* script_font(int id);
    // set_font_reset gets a function that makes the backend drop its font texture (ImGui_ImplDX11_InvalidateDeviceObjects),
    // fonts_prepare() before the backend's new frame rebuilds the fonts when a script added one and calls it
    void set_font_reset(void (*cb)());
    void fonts_prepare();
    ImFont* font_logo();
    ImFont* font_logo_small();
    ImFont* font_code();

    // inner width of the card the widgets are in right now
    float card_width();

    // sidebar
    bool tab(const char* label, bool active);

    // pages are two columns of cards, every widget sizes itself to the card it's in
    void page_begin();
    // draws the card backgrounds, call after the page content
    void page_end();
    // what the page looked like before a script draws into it. when the script breaks halfway, page_rollback puts
    // everything back so the half drawn widgets never show up (call it after closing the open sections, then draw the error)
    struct PageMark
    {
        bool valid = false;
        int cur = 0, count = 0, vtx = 0, cards = 0;
        int cmds[4] = {}, idx[4] = {}, elems[4] = {};
        float w = 0.f, col_y[2] = {}, cx = 0.f, cy = 0.f, mx = 0.f, my = 0.f;
    };
    PageMark page_mark();
    void page_rollback(const PageMark& m);
    // a card with id as its title, goes into whichever column is shorter, wide spans both
    void section_begin(const char* id, bool wide = false);
    void section_end();

    // everything between these is drawn greyed out and can't be clicked
    void push_disabled(bool disabled = true);
    void pop_disabled();

    bool checkbox(const char* label, bool* v, bool enabled = true);
    // checkbox with a small key chip / color swatch right after the label, on the same row
    bool checkbox_key(const char* label, bool* v, int* vk, bool enabled = true, int* mode = nullptr);
    bool checkbox_color(const char* label, bool* v, float* rgba, bool enabled = true);
    bool choice(const char* label, int* v, const char* const* items, int count, bool enabled = true);
    bool slider_int(const char* label, int* v, int mn, int mx, const char* fmt, bool enabled = true);
    // same with decimals (0 to 6), the value snaps to that many decimals
    bool slider_float(const char* label, float* v, float mn, float mx, int decimals = 2, bool enabled = true);
    // width 0 = as wide as the text needs, otherwise that many pixels
    bool button(const char* label, float width = 0.f);
    // tab strip inside a page or window, returns the selected tab (0 based) and remembers it per label. draw the content of each tab yourself
    int tab_bar(const char* label, const std::vector<std::string>& names);
    void same_line();
    // same, with your own space in pixels between the two
    void same_line(float spacing);
    // empty vertical space inside a card
    void gap(float h);
    // empty space and a thin line that also work on a page or window outside of cards, they move the layout down
    void spacer(float h);
    void separator();
    // back to the full width of the card after set_item_width
    void reset_item_width();
    // screen position of the layout cursor, to put something next to a taller widget and come back
    struct Pos
    {
        float x, y;
    };
    // width of the next widgets (inputs, dropdowns), returns the old one to put back afterwards
    float set_item_width(float w);
    Pos cursor();
    void set_cursor(Pos p);
    // room left to the right and down, inside a floating window or a pane this is the room that is left in it
    Pos content_avail();

    // floating window in the menu style: header with the title and a close button (drag it by the header), resize
    // from the bottom right corner. draws on top of the menu and is not tied to a tab. when it returns true, call
    // window_end() after the content. *open false = nothing is drawn. the size is only the first time, then it stays.
    // cards (section_begin) work inside it like on a page, scroll true lets the content scroll when it is taller than the window
    bool window_begin(const char* id, const char* title, bool* open, float width, float height, float min_w = 420.f, float min_h = 240.f, bool scroll = false);
    // window with options. place puts it at x/y now: ax/ay say from which side (-1 left or top, 0 center, 1 right or bottom), x/y is the distance from that side (from the middle for 0).
    // no title bar means no header and no close button, background false draws no window background, opacity (0 to 1) is the opacity of the window background and border only, the cards and widgets stay as they are
    struct WindowOpts
    {
        bool resizable = true;
        bool movable = true;
        bool title_bar = true;
        bool background = true;
        float opacity = 1.f;
        bool place = false;
        // raw: nothing of ours, no title bar, background, padding or scrollbar, the content is only what the script draws
        bool raw = false;
        // hud: only shows, takes no input, never takes the focus
        bool hud = false;
        int ax = -1, ay = -1;
        float x = 0.f, y = 0.f;
    };
    bool window_begin(const char* id, const char* title, bool* open, float width, float height, float min_w, float min_h, bool scroll,
                      const WindowOpts& o);
    void window_end();
    // scrolling box with the dark list background, w/h are its size, call pane_end() always. scroll false = no
    // scrollbar, bg false = no background (to put one inside another)
    void pane_begin(const char* id, float w, float h, bool scroll = true, bool bg = true);
    void pane_end();
    // small heading in a pane
    void caption(const char* text);
    // clickable block: title (bright) and body (dim) both wrap to the width, true when clicked
    // full (optional) is shown in a toast style card next to the pane while the entry is hovered
    bool entry(const char* id, const char* title, const char* body, const char* full = nullptr);
    // puts text at the caret of the code_editor with that id on its next frame (replaces the selection),
    // caret_back moves the caret that many characters back afterwards
    void code_editor_insert(const char* id, const std::string& text, int caret_back = 0);

    // find in a code_editor: the needle (case does not matter) is highlighted everywhere, the first match from the caret gets selected when it changes. an empty needle turns it off.
    // call code_editor_find every frame with the text of your search box, step jumps to the next (1) or previous (-1) match, same as F3 / Shift+F3 in the editor
    void code_editor_find(const char* id, const char* needle);
    void code_editor_find_step(const char* id, int dir);
    // number of matches of the needle in the text (one frame behind)
    int code_editor_find_count(const char* id);

    // drawn every frame by the menu after the page, whatever tab is open, only while the menu is up
    void add_floating(void (*draw)(void*), void* user);
    void remove_floating(void* user);
    // wraps at spaces when it gets too wide (a word without spaces like an address stays whole), \n starts a new line
    void text(const char* text, float alpha = 1.f);
    // one line of fixed height that never wraps, too long text ends with ... and shows in full on hover. keeps its height when empty, for status rows that must not move the layout
    void text_line(const char* text, float alpha = 1.f);
    // value list row: label on the left, value on the right, a value too long for the row goes under the label
    void kv(const char* label, const char* value);
    bool input_text(const char* label, char* buf, int size, const char* hint);
    // same with a width (0 = the default one), enter (optional) is true on the frame Enter was pressed, the box keeps the focus after that
    bool input_text_ex(const char* label, char* buf, int size, const char* hint, bool* enter, float width = 0.f);
    // one line input that matches a button (same height, same look, centered like it), for a toolbar: put it after same_line() next to buttons. enter works like in input_text_ex, input_focus("id") focuses it
    bool input_bar(const char* id, char* buf, int size, const char* hint, bool* enter, float width);
    // the box with this label takes the keyboard focus (and selects its text) when it is drawn next
    void input_focus(const char* label);
    // swatch that opens a picker, rgba 0..1
    bool color(const char* label, float* rgba, bool enabled = true);
    // click then press a key, esc cancels, backspace clears. vk is a windows virtual key, 0 = none
    // mode (optional) turns on the right click menu of the key box: 0 Toggle, 1 Hold. the widget only stores the choice, input.bind in lua (or your own code) does the toggle / hold logic
    bool keybind(const char* label, int* vk, int* mode = nullptr);
    // text of a key for a chip, "F5", "Mouse 4", "None"
    void key_name(int vk, char* buf, int n);
    // true while a keybind box waits for a key
    bool keybind_waiting();
    // dropdown where you can tick several, values[i] is the flag for items[i]
    bool multi_combo(const char* label, const char* const* items, bool* const* values, int count);
    // same dropdown but only one can be picked, closes on click
    // marks (optional, one per item) puts a green dot on the items that are true, in the open list
    bool combo(const char* label, int* v, const char* const* items, int count, bool enabled = true, const bool* marks = nullptr);
    // returns 1 when a row got selected, 2 on double click. scrolls when there are more items than rows,
    // marks (optional, one per item) puts a dot at the right end of an item: 0 none, 1 green, 2 yellow, 3 red,
    // width 0 = the card width, a label starting with ## hides the label row
    int list(const char* label, int* selected, const std::vector<std::string>& items, int rows = 4, const unsigned char* marks = nullptr,
             float width = 0.f, const char* empty_text = "no configs");
    // multi line lua editor, width 0 = the card width, true when the text changed
    bool code_editor(const char* id, std::string& text, float height = 240.f, float width = 0.f, bool wrap = true);

    void waves(ImDrawList* dl, float x0, float x1, float bottom, float radius);
}
