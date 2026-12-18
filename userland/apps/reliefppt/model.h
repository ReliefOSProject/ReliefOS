#ifndef RELIEFPPT_MODEL_H
#define RELIEFPPT_MODEL_H
#include "storage.h"

namespace rp {
constexpr size_t MaxSlides = 500, MaxObjectsPerSlide = 256, MaxObjects = 20000,
    MaxAssets = 256, MaxAssetBytes = 64u * 1024u * 1024u, MaxTextBytes = 32768,
    MaxNotesBytes = 65536, MaxFileBytes = 96u * 1024u * 1024u;
constexpr uint16_t MaxSlideAdvanceSeconds = 3600;
constexpr uint16_t DefaultAnimationDuration = 350, MaxAnimationTime = 10000;

enum class Kind : uint8_t { Text, Rectangle, Ellipse, Line, Arrow, Image };
enum class Alignment : uint8_t { Left, Center, Right };
enum class Layout : uint8_t { Blank, Title, Content, TwoColumns };
enum class Align : uint8_t { Left, CenterX, Right, Top, CenterY, Bottom };
enum class Layer : uint8_t { Top, Bottom, Up, Down };
enum class SlideNumbering : uint8_t { Disabled, All, AfterFirst };
enum class ObjectAnimation : uint8_t { Disabled, Appear, FlyIn };
enum class AnimationTrigger : uint8_t { OnClick, WithPrevious, AfterPrevious };
enum class SlideTransition : uint8_t { Disabled, Wipe, Push };
enum class MasterAction : uint8_t { UseCurrent, InheritCurrent, InheritAll, DetachCurrent, Remove };

struct TextMatch {
    size_t slide = SIZE_MAX;
    uint32_t object = 0;
    size_t offset = 0;
};

struct Rect { float x = 0, y = 0, w = 240, h = 100; };
struct Style {
    uint32_t text = 0x202020, fill = 0xdce9f7, stroke = 0x3976ac;
    float font_size = 28, line_width = 2;
    uint8_t family = 0; // 0 SimSun, 1 Liberation Sans, 2 Liberation Mono
    bool bold = false, italic = false, underline = false, bullets = false,
        filled = false, outlined = false;
    Alignment alignment = Alignment::Left;
};
struct AnimationTiming {
    AnimationTrigger trigger = AnimationTrigger::OnClick;
    uint16_t order = 0, delay_ms = 0, duration_ms = DefaultAnimationDuration;
    bool operator==(const AnimationTiming &other) const {
        return trigger == other.trigger && order == other.order && delay_ms == other.delay_ms && duration_ms == other.duration_ms;
    }
    bool configured() const { return !(*this == AnimationTiming{}); }
};
struct Object {
    uint32_t id = 0;
    Kind kind = Kind::Text;
    ObjectAnimation animation = ObjectAnimation::Disabled;
    AnimationTiming timing;
    Rect rect;
    Style style;
    Text text;
    uint32_t asset = UINT32_MAX;
};
struct Asset { uint32_t width = 0, height = 0; Text rgba; };
struct Slide {
    uint32_t background = 0xffffff;
    bool hidden = false;
    bool is_master = false, inherits_master = false, override_background = false;
    uint16_t advance_seconds = 0; // Zero advances on command only.
    SlideTransition transition = SlideTransition::Disabled;
    Text notes;
    Array<Object> objects;
    bool clone_from(const Slide &other);
    size_t animation_count() const;
    ObjectAnimation animation_at(size_t index) const;
    size_t animation_indices(size_t (&ordered)[MaxObjectsPerSlide]) const;
};
struct AnimationPlan {
    struct Cue { size_t object; uint32_t start_ms, end_ms; };
    struct Group { size_t first, count; uint32_t total_ms; };
    Cue cues[MaxObjectsPerSlide]{};
    Group groups[MaxObjectsPerSlide + 1]{};
    size_t count = 0, group_count = 1;
    void build(const Slide &);
    void frame(size_t group, uint32_t elapsed, float (&progress)[MaxObjectsPerSlide]) const;
};
struct Deck {
    float width = 960, height = 540;
    uint32_t next_id = 1;
    uint64_t revision = 1;
    SlideNumbering numbering = SlideNumbering::Disabled;
    bool loop_show = false;
    Text title, author;
    Array<Slide> slides;
    Array<Asset> assets;
    bool init();
    bool clone_from(const Deck &other);
    bool validate(Text &error) const;
    Object *object(size_t slide, uint32_t id);
    const Object *object(size_t slide, uint32_t id) const;
    size_t visible_from(size_t first) const; // At or after first.
    size_t visible_before(size_t limit) const; // Strictly before limit.
    size_t next_in_show(size_t index) const;
    size_t previous_in_show(size_t index) const;
    const Slide *master_slide() const;
    const Slide *master_for(size_t index) const;
    void swap(Deck &other) noexcept;
};

bool valid_utf8(const char *, size_t); // Reject NUL and invalid scalars; allow LF/tab.

class Editor {
    struct History;
    History *history_ = nullptr;
    uint64_t revision_high_water_ = 1;
    bool commit_with_state(Deck &&candidate, size_t next_current,
        const Array<uint32_t> &next_selected);
public:
    Deck deck;
    size_t current = 0;
    Array<uint32_t> selected;
    Text error;
    Editor();
    ~Editor();
    Editor(const Editor &) = delete;
    Editor &operator=(const Editor &) = delete;
    bool commit(Deck &&candidate); // Validate, atomically swap, and prune selection.
    bool replace_deck(Deck &&candidate); // Fresh revision and clean history.
    void select(uint32_t id, bool additive = false);
    void select_all();
    void clear_selection();
    bool add_slide(Layout layout = Layout::Content);
    bool duplicate_slide();
    bool delete_slide();
    bool move_slide(int delta);
    bool set_slide_hidden(bool hidden);
    bool set_show_timing(uint16_t seconds, bool all_slides, bool loop);
    bool set_master(MasterAction);
    bool set_animation(ObjectAnimation, AnimationTiming timing = {});
    bool set_transition(SlideTransition, bool all_slides);
    bool insert_object(Object object, uint32_t *new_id = nullptr);
    bool insert_image(uint32_t width, uint32_t height, const char *rgba,
        size_t length, Rect rect, uint32_t *new_id = nullptr);
    bool update_objects(const Array<Object> &replacements); // Existing IDs only.
    bool delete_selected();
    bool duplicate_selected();
    bool copy_selected(Deck &fragment);
    bool paste_objects(const Deck &fragment);
    bool set_text(uint32_t id, const char *, size_t);
    TextMatch find_text(const Text &query, size_t first_slide, TextMatch from = {}, bool wrap = true) const;
    bool replace_text(const Text &query, const Text &replacement, size_t &count,
        const TextMatch *match = nullptr);
    bool set_notes(const char *, size_t);
    bool set_background(uint32_t rgb);
    bool set_numbering(SlideNumbering);
    bool resize_page(bool wide);
    bool align_selected(Align, bool to_slide = false);
    bool distribute_selected(bool horizontal);
    bool layer_selected(Layer);
    bool undo();
    bool redo();
    bool can_undo() const;
    bool can_redo() const;
};

bool example_deck(Deck &, Text &error); // Three Chinese slides with an embedded image.
}
#endif
