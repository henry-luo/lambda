#include "../lambda/module/radiant/loader_runtime_adapter.hpp"
#include "../lambda/module/radiant/radiant_runtime_init.hpp"
#include <gtest/gtest.h>
// the native-graphics cases observe gl_core's GLFW context directly
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "radiant/scene3d/scene3d.hpp"
#include "../lambda/module/radiant/scene3d_control_adapter.hpp"
#include "../lambda/module/radiant/scene3d_particles_adapter.hpp"
#include "../lambda/module/radiant/scene3d_physics_adapter.hpp"
#include "radiant/scene3d/scene3d_math.hpp"
#include "lib/image_hdr.h"
#include "radiant/animation_mixer.hpp"
#include "radiant/scene3d/scene3d_animation.hpp"
#include "radiant/scene3d/scene3d_audio_internal.hpp"
#include "radiant/scene3d/scene3d_source.hpp"
#include "radiant/scene3d/scene3d_physics.hpp"
#include "radiant/audio.hpp"
#include "radiant/audio_render.hpp"
#include "lib/endian.h"
#include "test_audio_fixture.hpp"
#include "lib/physics/physics_math.h"
#include "lib/math_utils.h"
#include "lib/procgen/rng.h"
#include "radiant/svg_animation.hpp"
#include "radiant/radiant.hpp"
#include "radiant/platform.hpp"
#include "radiant/layout.hpp"
#include "radiant/render.hpp"
#include "radiant/render_css3d.hpp"
#include "radiant/event.hpp"
#include "../lambda/js/js_runtime.h"
#include "../lambda/js/js_transpiler.hpp"
#include "../lambda/js/js_event_loop.h"
#include "../lambda/dom/realm/dom_realm.h"
#include "../lambda/runtime/lambda-root-frame.hpp"
#include "../lambda/runtime/lambda-number-runtime.hpp"
#include "../lambda/runtime/value_builder.hpp"
#include "../lambda/runtime/lambda-navigation.hpp"
#include "../lambda/runtime/root_vector.h"
#include "../lambda/runtime/heap_api.h"
#include "../lambda/runtime/runtime-state.h"
#include "../lambda/dom/dom.h"
#include "../lambda/dom/dom_events.h"
#include "../lambda/dom/dom_observers.h"
#include "lambda/input/input.hpp"
#include "lambda/input/input-parsers.h"
#include "lambda/format/format.h"
#include "lambda/core/mark_reader.hpp"
#include "lambda/core/lambda-error-data.h"
#include "lambda/core/lambda-decimal.hpp"
#include "../lambda/runtime/transpiler.hpp"
#include "../lambda/runtime/gc/gc_heap.h"
#include "lambda/input/css/dom_element.hpp"
#include "lambda/input/css/dom_blob_url.hpp"
#include "lambda/input/css/dom_lifecycle.hpp"
#include "lambda/input/css/css_parser.hpp"
#include "lambda/io/mark_builder.hpp"
#include "lambda/io/mark_editor.hpp"
#include "../lambda/module/radiant/radiant_dom_bridge.hpp"
#include "../lambda/module/radiant/radiant_history.hpp"
#include "../lambda/module/radiant/radiant_input_value.hpp"
#include "radiant/gl_core.hpp"
#include "lib/mem.h"
#include "lib/mem_factory.h"
#include "radiant/tagged.hpp"
#include "lib/mem_context.h"
#include "lib/log.h"
#include "lib/strbuf.h"
#include "lib/image.h"
#include "lib/time_util.h"
#include "lib/hash.h"
#include "lib/font/font_internal.h"
#include <time.h>
#include <float.h>
static unsigned srgb_byte(float linear);

TEST(Css3dProjection, RepeatedTextureMatchesExpandedImageAcrossViewerClipping) {
    const uint32_t tile_pixels[] = {0xff0000ff, 0xff00ff00, 0xffff0000, 0x80808080};
    uint32_t expanded[16 * 16];
    for (unsigned y = 0; y < 16; y++) for (unsigned x = 0; x < 16; x++)
        expanded[y * 16 + x] = tile_pixels[(y % 2) * 2 + x % 2];
    Rect tile = {-3, -5, 8, 6}, coverage = {-3, -5, 64, 48};
    Rect viewport = {0, 0, 48, 48};
    for (float perspective : {0.012f, -0.04f}) for (ScaleMode mode : {SCALE_MODE_NEAREST, SCALE_MODE_LINEAR_WRAP}) {
        SCOPED_TRACE(perspective);
        SCOPED_TRACE(mode);
        RdtMatrix transform = {1, 0, 12, 0, 1, 12, perspective, -0.007f, 1};
        uint32_t *repeated = nullptr, *reference = nullptr;
        Rect repeated_rect, reference_rect;
        ASSERT_TRUE(render_image_project_pixels(tile_pixels, 2, 2, 2, coverage,
            &transform, viewport, mode, true, &repeated, &repeated_rect, &tile));
        lam::Temp<uint32_t> owned_repeated(repeated);
        ASSERT_TRUE(render_image_project_pixels(expanded, 16, 16, 16, coverage,
            &transform, viewport, mode, true, &reference, &reference_rect));
        lam::Temp<uint32_t> owned_reference(reference);
        ASSERT_NE(repeated, nullptr); ASSERT_NE(reference, nullptr);
        ASSERT_FLOAT_EQ(repeated_rect.x, reference_rect.x); ASSERT_FLOAT_EQ(repeated_rect.y, reference_rect.y);
        ASSERT_FLOAT_EQ(repeated_rect.width, reference_rect.width); ASSERT_FLOAT_EQ(repeated_rect.height, reference_rect.height);
        size_t count = (size_t)repeated_rect.width * (size_t)repeated_rect.height;
        size_t visible = 0;
        for (size_t i = 0; i < count; i++) {
            if (reference[i] >> 24) visible++;
            for (unsigned channel = 0; channel < 4; channel++)
                EXPECT_NEAR((repeated[i] >> (channel * 8)) & 255,
                    (reference[i] >> (channel * 8)) & 255, mode == SCALE_MODE_NEAREST ? 0 : 1);
        }
        EXPECT_GT(visible, 400u);
    }
}

TEST(Css3dProjection, ParallelRowsMatchSerialViewportSampling) {
    const uint32_t pixels[] = {0xff0000ff, 0xff00ff00, 0xffff0000, 0x80808080};
    RdtMatrix transform = {1, 0, 110, 0, 1, 130, -.004f, .001f, 1};
    Rect destination = {-200, -150, 800, 700}, tile = {-3, -5, 8, 6};
    for (ScaleMode mode : {SCALE_MODE_NEAREST, SCALE_MODE_LINEAR_WRAP, SCALE_MODE_PIXELATED}) {
        uint32_t *parallel = nullptr, *serial = nullptr;
        Rect full, crop;
        ASSERT_TRUE(render_image_project_pixels(pixels, 2, 2, 2, destination, &transform,
            {0, 0, 440, 400}, mode, true, &parallel, &full, &tile));
        lam::Temp<uint32_t> owned_parallel(parallel);
        ASSERT_TRUE(render_image_project_pixels(pixels, 2, 2, 2, destination, &transform,
            {110, 100, 120, 90}, mode, true, &serial, &crop, &tile));
        lam::Temp<uint32_t> owned_serial(serial);
        ASSERT_NE(parallel, nullptr); ASSERT_NE(serial, nullptr);
        for (unsigned y = 0; y < (unsigned)crop.height; y++)
            for (unsigned x = 0; x < (unsigned)crop.width; x++) {
                size_t offset = (size_t)(crop.y - full.y + y) * (size_t)full.width +
                    (size_t)(crop.x - full.x + x);
                ASSERT_EQ(parallel[offset], serial[y * (size_t)crop.width + x]);
            }
    }
    render_pool_shutdown();
}

TEST(Css3dProjection, PreparedAlphaMatchesPerSampleConversionWithoutChangingSource) {
    uint32_t pixels[100 * 100];
    for (unsigned i = 0; i < 100 * 100; i++) pixels[i] = i * 2654435761u;
    RdtMatrix transform = {1, .01f, 0, 0, 1, 0, .001f, -.001f, 1};
    for (ScaleMode mode : {SCALE_MODE_NEAREST, SCALE_MODE_LINEAR_WRAP, SCALE_MODE_PIXELATED}) {
        uint32_t *prepared = nullptr, *per_sample = nullptr;
        Rect full, crop;
        ASSERT_TRUE(render_image_project_pixels(pixels, 100, 100, 100, {0, 0, 100, 100},
            &transform, {0, 0, 100, 100}, mode, true, &prepared, &full));
        lam::Temp<uint32_t> owned_prepared(prepared);
        ASSERT_TRUE(render_image_project_pixels(pixels, 100, 100, 100, {0, 0, 100, 100},
            &transform, {30, 30, 20, 20}, mode, true, &per_sample, &crop));
        lam::Temp<uint32_t> owned_per_sample(per_sample);
        ASSERT_NE(prepared, nullptr); ASSERT_NE(per_sample, nullptr);
        for (unsigned y = 0; y < (unsigned)crop.height; y++)
            for (unsigned x = 0; x < (unsigned)crop.width; x++)
                EXPECT_EQ(prepared[(size_t)(crop.y - full.y + y) * (size_t)full.width +
                    (size_t)(crop.x - full.x + x)], per_sample[y * (size_t)crop.width + x]);
    }
    for (unsigned i = 0; i < 100 * 100; i++) ASSERT_EQ(pixels[i], i * 2654435761u);
}

struct AnimationOracleTrack {
    const char* name;
    double times[5], values[20], incoming[40], outgoing[40];
    unsigned keys, components, type, interpolation, ending;
    bool tangents;
    double times_to_sample[12], expected[48];
    unsigned samples;
};
struct AnimationOracleStep {
    unsigned op, action;
    double a, b, c, values[5], time;
    const char* events;
};
struct AnimationOracleScenario {
    const char* name;
    bool additive;
    const AnimationOracleStep* steps;
    unsigned count;
};
#include "webgl/animation-oracle.inc"

TEST(AnimationCore, PinnedThreeTypedInterpolationOracle) {
    for (const auto& fixture : animation_oracle_tracks) {
        SCOPED_TRACE(fixture.name);
        AnimationTrackView track = {fixture.times, fixture.values, nullptr,
            fixture.tangents ? fixture.incoming : nullptr, fixture.tangents ? fixture.outgoing : nullptr,
            fixture.keys, fixture.components, (AnimationValueType)fixture.type, (AnimationInterpolation)fixture.interpolation,
            (AnimationEnding)fixture.ending, (AnimationEnding)fixture.ending};
        ASSERT_TRUE(animation_track_validate(track));
        for (unsigned sample = 0; sample < fixture.samples; sample++) {
            double value[4] = {};
            ASSERT_TRUE(animation_track_sample(track, fixture.times_to_sample[sample], value));
            for (unsigned c = 0; c < fixture.components; c++)
                EXPECT_NEAR(value[c], fixture.expected[sample * fixture.components + c], 2e-7)
                    << "at " << fixture.times_to_sample[sample] << " component " << c;
        }
    }
}

struct AnimationTestBinding {
    AnimationValue values[2];
    StrBuf* events;
    unsigned writes;
    static bool read(void* owner, uint64_t property, AnimationValue* value) {
        auto* state = (AnimationTestBinding*)owner;
        if (property >= 2) return false;
        *value = state->values[property]; return true;
    }
    static bool write(void* owner, uint64_t property, const AnimationValue* value) {
        auto* state = (AnimationTestBinding*)owner;
        if (property >= 2) return false;
        state->values[property] = *value; state->writes++; return true;
    }
    static void event(void* owner, uint64_t action, const char* type, double detail) {
        auto* state = (AnimationTestBinding*)owner;
        strbuf_append_format(state->events, "%s:%llu:%.0f;", type, (unsigned long long)(action - 1), detail);
    }
};

// Wide values keep their own storage across sampling, cloning, and restoration.
struct AnimationWideBinding {
    static constexpr unsigned width = 57;
    double values[width];
    static bool read(void* owner, uint64_t property, AnimationValue* value) {
        if (property || value->count != width || !value->extended) return false;
        value->type = ANIMATION_VECTOR;
        memcpy(value->extended, ((AnimationWideBinding*)owner)->values, sizeof(values));
        return true;
    }
    static bool write(void* owner, uint64_t property, const AnimationValue* value) {
        if (property || value->count != width || !value->extended) return false;
        memcpy(((AnimationWideBinding*)owner)->values, value->extended, sizeof(values));
        return true;
    }
};
TEST(AnimationCore, WideVectorMixingCloneAndRestorationKeepEveryComponent) {
    AnimationWideBinding binding = {};
    double times[] = {0, 1}, samples[2 * AnimationWideBinding::width], reference[AnimationWideBinding::width];
    for (unsigned i = 0; i < AnimationWideBinding::width; i++) {
        binding.values[i] = i * .01;
        samples[i] = i; samples[AnimationWideBinding::width + i] = i + 2;
        reference[i] = i;
    }
    AnimationChannelBlend blend = {0.5, reference};
    AnimationChannelView channel = {{times,samples,nullptr,nullptr,nullptr,2,AnimationWideBinding::width,
        ANIMATION_VECTOR,ANIMATION_LINEAR},0,&blend};
    AnimationClipView clip = {1,1,&channel,1,true};
    auto* mixer = animation_mixer_create(&binding,{AnimationWideBinding::read,AnimationWideBinding::write,nullptr});
    ASSERT_NE(mixer,nullptr);
    AnimationChannelView too_wide = channel;
    too_wide.track.components = ANIMATION_VALUE_COMPONENT_LIMIT + 1;
    EXPECT_EQ(animation_mixer_action(mixer,{2,1,&too_wide,1,true}),nullptr);
    auto* action = animation_mixer_action(mixer,clip);
    ASSERT_NE(action,nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(mixer,.5));
    for (unsigned i = 0; i < AnimationWideBinding::width; i++) EXPECT_NEAR(binding.values[i],i*.01+.5,1e-12);
    AnimationWideBinding clone_binding = binding;
    auto* clone = animation_mixer_clone(mixer,&clone_binding,{AnimationWideBinding::read,AnimationWideBinding::write,nullptr});
    ASSERT_NE(clone,nullptr);
    ASSERT_TRUE(animation_mixer_update(clone,.25));
    for (unsigned i = 0; i < AnimationWideBinding::width; i++) {
        EXPECT_NEAR(binding.values[i],i*.01+.5,1e-12);
        EXPECT_NEAR(clone_binding.values[i],i*.01+.75,1e-12);
    }
    animation_mixer_destroy(clone);
    animation_mixer_destroy(mixer);
    for (unsigned i = 0; i < AnimationWideBinding::width; i++) EXPECT_NEAR(binding.values[i],i*.01,1e-12);
}
TEST(AnimationCore, WideVectorsMixTwoNormalActionsWithoutAliasingTheirStorage) {
    AnimationWideBinding binding = {};
    double times[] = {0, 1}, first[2 * AnimationWideBinding::width], second[2 * AnimationWideBinding::width];
    for (unsigned i = 0; i < AnimationWideBinding::width; i++) {
        first[i] = i; first[AnimationWideBinding::width+i] = i+2;
        second[i] = i+4; second[AnimationWideBinding::width+i] = i+6;
    }
    AnimationChannelBlend blend[] = {{.25,nullptr},{.75,nullptr}};
    AnimationChannelView channels[] = {
        {{times,first,nullptr,nullptr,nullptr,2,AnimationWideBinding::width,ANIMATION_VECTOR,ANIMATION_LINEAR},0,&blend[0]},
        {{times,second,nullptr,nullptr,nullptr,2,AnimationWideBinding::width,ANIMATION_VECTOR,ANIMATION_LINEAR},0,&blend[1]}};
    auto* mixer = animation_mixer_create(&binding,{AnimationWideBinding::read,AnimationWideBinding::write,nullptr});
    ASSERT_NE(mixer,nullptr);
    auto* a = animation_mixer_action(mixer,{1,1,&channels[0],1,false});
    auto* b = animation_mixer_action(mixer,{2,1,&channels[1],1,false});
    ASSERT_NE(a,nullptr); ASSERT_NE(b,nullptr);
    ASSERT_TRUE(animation_action_play(a)); ASSERT_TRUE(animation_action_play(b));
    ASSERT_TRUE(animation_mixer_update(mixer,.5));
    for (unsigned i = 0; i < AnimationWideBinding::width; i++) EXPECT_NEAR(binding.values[i],i+4,1e-12);
    ASSERT_TRUE(animation_action_stop(a));
    ASSERT_TRUE(animation_action_stop(b));
    for (double value : binding.values) EXPECT_DOUBLE_EQ(value,0);
    animation_mixer_destroy(mixer);
}

TEST(AnimationCore, PinnedThreeActionsMixingAndEventsOracle) {
    const double times[2][3] = {{0,1,2},{0,.5,1}};
    const double numbers[2][3] = {{2,10,4},{-3,5,9}};
    const double half = sqrt(.5);
    const double quaternions[2][12] = {{0,0,0,1,0,half,0,half,0,1,0,0},{0,0,0,1,half,0,0,half,1,0,0,0}};
    for (const auto& fixture : animation_oracle_scenarios) {
        SCOPED_TRACE(fixture.name);
        AnimationTestBinding binding = {};
        binding.events = strbuf_new();
        binding.values[0].type = ANIMATION_NUMBER; binding.values[0].count = 1; binding.values[0].numbers[0] = 7;
        binding.values[1].type = ANIMATION_QUATERNION; binding.values[1].count = 4;
        binding.values[1].numbers[2] = sin(.25); binding.values[1].numbers[3] = cos(.25);
        auto* mixer = animation_mixer_create(&binding, {AnimationTestBinding::read, AnimationTestBinding::write, AnimationTestBinding::event});
        ASSERT_NE(mixer, nullptr);
        AnimationChannelView channels[2][2] = {};
        AnimationActionState* actions[2] = {};
        for (unsigned i = 0; i < 2; i++) {
            channels[i][0] = {{times[i],numbers[i],nullptr,nullptr,nullptr,3,1,ANIMATION_NUMBER,ANIMATION_LINEAR},0};
            channels[i][1] = {{times[i],quaternions[i],nullptr,nullptr,nullptr,3,4,ANIMATION_QUATERNION,ANIMATION_LINEAR},1};
            AnimationClipView clip = {i+1,i ? 1.0 : 2.0,channels[i],2,i && fixture.additive};
            actions[i] = animation_mixer_action(mixer, clip); ASSERT_NE(actions[i], nullptr);
            EXPECT_EQ(animation_mixer_action(mixer, clip), actions[i]);
        }
        for (unsigned index = 0; index < fixture.count; index++) {
            const auto& step = fixture.steps[index]; auto* action = actions[step.action];
            SCOPED_TRACE(index); strbuf_reset(binding.events);
            switch (step.op) {
                case 0: ASSERT_TRUE(animation_mixer_update(mixer,step.a)); break;
                case 1: ASSERT_TRUE(animation_mixer_set_time(mixer,step.a)); break;
                case 2: ASSERT_TRUE(animation_action_play(action)); break;
                case 3: ASSERT_TRUE(animation_action_stop(action)); break;
                case 4: animation_action_reset(action); break;
                case 5: action->weight=step.a; break;
                case 6: action->time_scale=step.a; break;
                case 7: action->loop=(AnimationLoopMode)(unsigned)step.a; action->repetitions=step.b; break;
                case 8: action->clamp=step.a; break;
                case 9: action->paused=step.a; break;
                case 10: action->enabled=step.a; break;
                case 11: ASSERT_TRUE(animation_action_fade(action,step.a,step.b)); break;
                case 12: ASSERT_TRUE(animation_action_crossfade(action,actions[(unsigned)step.a],step.b,step.c)); break;
                case 13: ASSERT_TRUE(animation_action_warp(action,step.a,step.b,step.c)); break;
                case 14: action->scheduled=true; action->scheduled_start=step.a; break;
                case 15: ASSERT_TRUE(animation_mixer_time_scale(mixer,step.a)); break;
                case 16: ASSERT_TRUE(animation_mixer_uncache(mixer,action)); actions[step.action]=nullptr; break;
                default: FAIL();
            }
            EXPECT_NEAR(animation_mixer_time(mixer),step.time,1e-12);
            EXPECT_NEAR(binding.values[0].numbers[0],step.values[0],2e-6);
            for (unsigned c=0;c<4;c++) EXPECT_NEAR(binding.values[1].numbers[c],step.values[c+1],2e-6) << "component " << c;
            EXPECT_STREQ(binding.events->str,step.events);
        }
        animation_mixer_destroy(mixer);
        EXPECT_DOUBLE_EQ(binding.values[0].numbers[0],7);
        strbuf_free(binding.events);
    }
}

TEST(AnimationCore, RejectsMalformedTracksAndInvalidBindingsBeforePlayback) {
    double times[] = {0,1,2}, values[] = {0,1,0};
    AnimationTrackView track = {times,values,nullptr,nullptr,nullptr,3,1,ANIMATION_NUMBER,ANIMATION_LINEAR};
    ASSERT_TRUE(animation_track_validate(track));
    times[1] = -1; EXPECT_FALSE(animation_track_validate(track)); times[1]=1;
    values[1] = NAN; EXPECT_FALSE(animation_track_validate(track)); values[1]=1;
    track.type=ANIMATION_QUATERNION; EXPECT_FALSE(animation_track_validate(track)); track.type=ANIMATION_NUMBER;
    AnimationTestBinding binding = {}; binding.values[0].type=ANIMATION_NUMBER;binding.values[0].count=1;
    auto* mixer = animation_mixer_create(&binding,{AnimationTestBinding::read,AnimationTestBinding::write,nullptr}); ASSERT_NE(mixer,nullptr);
    AnimationChannelView channels[] = {{track,0},{track,9}};
    EXPECT_EQ(animation_mixer_action(mixer,{1,2,channels,2,false}),nullptr);
    auto* action = animation_mixer_action(mixer,{1,2,channels,1,false}); ASSERT_NE(action,nullptr);
    ASSERT_TRUE(animation_action_play(action)); EXPECT_TRUE(animation_mixer_active(mixer));
    action->paused=true; EXPECT_FALSE(animation_mixer_active(mixer));
    ASSERT_TRUE(animation_action_fade(action,1,false)); EXPECT_TRUE(animation_mixer_active(mixer));
    EXPECT_FALSE(animation_mixer_update(mixer,INFINITY));
    ASSERT_TRUE(animation_mixer_uncache(mixer,action)); EXPECT_FALSE(animation_mixer_active(mixer));
    EXPECT_EQ(binding.writes,1u);
    animation_mixer_destroy(mixer);
}

TEST(AnimationCore, ChannelMasksCombineActionWeightsAndRetainBaseContribution) {
    AnimationTestBinding binding = {};
    for (unsigned i = 0; i < 2; i++) {
        binding.values[i].type = ANIMATION_NUMBER;
        binding.values[i].count = 1;
        binding.values[i].numbers[0] = i ? -2 : 10;
    }
    auto* mixer = animation_mixer_create(&binding, {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
    ASSERT_NE(mixer, nullptr);
    const double times[] = {0}, values[] = {20, 100, 30, 6};
    AnimationChannelBlend masks[] = {{.5, nullptr}, {0, nullptr}};
    AnimationChannelView first[2] = {}, second[2] = {};
    for (unsigned i = 0; i < 2; i++) {
        first[i] = {
            {times, values + i, nullptr, nullptr, nullptr, 1, 1, ANIMATION_NUMBER, ANIMATION_LINEAR}, i, masks + i};
        second[i] = {{times, values + 2 + i, nullptr, nullptr, nullptr, 1, 1, ANIMATION_NUMBER, ANIMATION_LINEAR}, i};
    }
    auto* a = animation_mixer_action(mixer, {1, 2, first, 2, false});
    auto* b = animation_mixer_action(mixer, {2, 2, second, 2, false});
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    a->weight = .5;
    b->weight = .75;
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_mixer_update(mixer, .25));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 12.5);
    EXPECT_DOUBLE_EQ(binding.values[1].numbers[0], -2);
    masks[0].weight = 1; // admission owns its copy even if the caller later edits its descriptor.
    ASSERT_TRUE(animation_mixer_update(mixer, 0));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 12.5);
    masks[1].weight = .5;
    ASSERT_TRUE(animation_action_set_blend(b, masks, 2));
    ASSERT_TRUE(animation_action_play(b));
    ASSERT_TRUE(animation_mixer_update(mixer, .25));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 27.5);
    EXPECT_DOUBLE_EQ(binding.values[1].numbers[0], 1);
    masks[0].weight = 0;
    masks[1].weight = 1;
    ASSERT_TRUE(animation_action_fade(a, 2, false));
    AnimationEnvelope fade = a->fade;
    ASSERT_TRUE(animation_action_set_blend(a, masks, 2));
    EXPECT_DOUBLE_EQ(a->time, .5);
    EXPECT_DOUBLE_EQ(a->fade.begin, fade.begin);
    EXPECT_DOUBLE_EQ(a->fade.end, fade.end);
    ASSERT_TRUE(animation_mixer_update(mixer, 0));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 25);
    EXPECT_DOUBLE_EQ(binding.values[1].numbers[0], 52);
    ASSERT_TRUE(animation_mixer_uncache(mixer, b));
    ASSERT_TRUE(animation_mixer_update(mixer, 0));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 10);
    EXPECT_DOUBLE_EQ(binding.values[1].numbers[0], 49);
    animation_mixer_destroy(mixer);
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 10);
    EXPECT_DOUBLE_EQ(binding.values[1].numbers[0], -2);
}

TEST(AnimationCore, ReferencePoseLayersCopyNumericInputsAndPreserveLegacyDeltas) {
    for (auto type : {ANIMATION_NUMBER, ANIMATION_VECTOR, ANIMATION_COLOR}) {
        SCOPED_TRACE(type);
        AnimationTestBinding binding = {};
        auto& value = binding.values[0];
        value.type = type;
        value.count = type == ANIMATION_NUMBER ? 1 : 3;
        const double times[] = {0}, samples[] = {14, 28, 42};
        double reference[] = {10, 20, 30};
        for (unsigned i = 0; i < value.count; i++) {
            value.numbers[i] = 7 + i;
        }
        auto* mixer =
            animation_mixer_create(&binding, {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
        ASSERT_NE(mixer, nullptr);
        AnimationChannelBlend mask = {.4, reference};
        AnimationChannelView channel = {
            {times, samples, nullptr, nullptr, nullptr, 1, value.count, type, ANIMATION_LINEAR}, 0, &mask};
        auto* action = animation_mixer_action(mixer, {1, 1, &channel, 1, true});
        ASSERT_NE(action, nullptr);
        action->weight = .5;
        ASSERT_TRUE(animation_action_play(action));
        reference[0] = -100;
        mask.weight = 0;
        ASSERT_TRUE(animation_mixer_update(mixer, .5));
        for (unsigned i = 0; i < value.count; i++) {
            EXPECT_NEAR(value.numbers[i], 7 + i + .2 * (4 + 4 * i), 1e-12);
        }
        AnimationChannelBlend legacy = {};
        ASSERT_TRUE(animation_action_set_blend(action, &legacy, 1));
        ASSERT_TRUE(animation_mixer_update(mixer, 0));
        for (unsigned i = 0; i < value.count; i++) {
            EXPECT_NEAR(value.numbers[i], 7 + i + .5 * samples[i], 1e-12);
        }
        animation_mixer_destroy(mixer);
    }
}

TEST(AnimationCore, ReferenceQuaternionDeltasUseLocalOrderShortestArcsAndNormalization) {
    for (double sign : {-3.0, 2.0}) {
        for (double mask_weight : {0.0, .25, 1.0}) {
            AnimationTestBinding binding = {};
            PhysicsQuat base = peuler({.3, -.2, .4});
            PhysicsQuat reference_rotation = peuler({-.5, .6, .2});
            PhysicsQuat local_delta = peuler({0, .8, 0});
            PhysicsQuat sampled = pqmul(reference_rotation, local_delta);
            binding.values[0].type = ANIMATION_QUATERNION;
            binding.values[0].count = 4;
            memcpy(binding.values[0].numbers, &base, sizeof(base));
            const double times[] = {0};
            double reference[] = {reference_rotation.x * sign, reference_rotation.y * sign, reference_rotation.z * sign,
                                  reference_rotation.w * sign};
            AnimationChannelBlend blend = {mask_weight, reference};
            AnimationChannelView channel = {
                {times, &sampled.x, nullptr, nullptr, nullptr, 1, 4, ANIMATION_QUATERNION, ANIMATION_LINEAR},
                0,
                &blend};
            auto* mixer =
                animation_mixer_create(&binding, {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
            ASSERT_NE(mixer, nullptr);
            auto* action = animation_mixer_action(mixer, {1, 1, &channel, 1, true});
            ASSERT_NE(action, nullptr);
            ASSERT_TRUE(animation_action_play(action));
            ASSERT_TRUE(animation_mixer_update(mixer, .5));
            PhysicsQuat expected = pqmul(base, peuler({0, .8 * mask_weight, 0}));
            const double* actual = binding.values[0].numbers;
            double dot =
                actual[0] * expected.x + actual[1] * expected.y + actual[2] * expected.z + actual[3] * expected.w;
            EXPECT_NEAR(fabs(dot), 1, 1e-12);
            EXPECT_NEAR(hypot(hypot(actual[0], actual[1]), hypot(actual[2], actual[3])), 1, 1e-12);
            animation_mixer_destroy(mixer);
        }
    }
}

TEST(AnimationCore, InvalidLayerUpdatesAreAtomicAndAdmissionDoesNotLinkPartialActions) {
    AnimationTestBinding binding = {};
    binding.values[0].type = ANIMATION_NUMBER;
    binding.values[0].count = 1;
    binding.values[0].numbers[0] = 5;
    const double times[] = {0}, samples[] = {12};
    double reference[] = {8};
    AnimationChannelBlend blend = {.5, reference};
    AnimationChannelView channel = {
        {times, samples, nullptr, nullptr, nullptr, 1, 1, ANIMATION_NUMBER, ANIMATION_LINEAR}, 0, &blend};
    auto* mixer = animation_mixer_create(&binding, {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
    ASSERT_NE(mixer, nullptr);
    auto* action = animation_mixer_action(mixer, {1, 2, &channel, 1, true});
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(mixer, .5));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 7);
    for (double weight : {-1.0, 1.01, (double)NAN, (double)INFINITY}) {
        blend.weight = weight;
        EXPECT_FALSE(animation_action_set_blend(action, &blend, 1));
        EXPECT_EQ(animation_mixer_action(mixer, {2, 2, &channel, 1, true}), nullptr);
        EXPECT_DOUBLE_EQ(action->time, .5);
        ASSERT_TRUE(animation_mixer_update(mixer, 0));
        EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 7);
    }
    blend.weight = .5;
    reference[0] = NAN;
    EXPECT_FALSE(animation_action_set_blend(action, &blend, 1));
    reference[0] = 8;
    EXPECT_FALSE(animation_action_set_blend(action, &blend, 0));
    EXPECT_FALSE(animation_action_set_blend(action, &blend, 1025));
    EXPECT_FALSE(animation_action_set_blend(action, nullptr, 1));
    EXPECT_EQ(animation_mixer_action(mixer, {2, 2, &channel, 1, false}), nullptr);
    ASSERT_TRUE(animation_mixer_update(mixer, 0));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 7);
    channel.blend = nullptr;
    auto* ordinary = animation_mixer_action(mixer, {2, 2, &channel, 1, false});
    ASSERT_NE(ordinary, nullptr);
    EXPECT_FALSE(animation_action_set_blend(ordinary, &blend, 1));
    animation_mixer_destroy(mixer);
}

TEST(AnimationCore, AdditiveReferencesRejectDiscreteTracksAndZeroQuaternions) {
    for (auto type : {ANIMATION_BOOLEAN, ANIMATION_STRING, ANIMATION_QUATERNION}) {
        AnimationTestBinding binding = {};
        binding.values[0].type = type;
        binding.values[0].count = type == ANIMATION_QUATERNION ? 4 : 1;
        binding.values[0].numbers[3] = 1;
        const double times[] = {0}, samples[] = {0, 0, 0, 1}, reference[] = {0, 0, 0, 0};
        const char* strings[] = {"value"};
        AnimationChannelBlend blend = {1, reference};
        AnimationChannelView channel = {
            {times, samples, strings, nullptr, nullptr, 1, binding.values[0].count, type, ANIMATION_DISCRETE},
            0,
            &blend};
        auto* mixer =
            animation_mixer_create(&binding, {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
        ASSERT_NE(mixer, nullptr);
        EXPECT_EQ(animation_mixer_action(mixer, {1, 1, &channel, 1, true}), nullptr);
        channel.blend = nullptr;
        EXPECT_NE(animation_mixer_action(mixer, {1, 1, &channel, 1, true}), nullptr);
        animation_mixer_destroy(mixer);
    }
}

TEST(AnimationCore, StagedPlaybackTransferKeepsOrderClocksAndUntouchedNativeMasks) {
    AnimationTestBinding source = {}, target = {};
    source.values[0].type = ANIMATION_NUMBER;
    source.values[0].count = 1;
    source.values[0].numbers[0] = 5;
    source.values[1].type = ANIMATION_QUATERNION;
    source.values[1].count = 4;
    source.values[1].numbers[3] = 1;
    target = source;
    auto* previous =
        animation_mixer_create(&source, {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
    auto* staged = animation_mixer_create(&target, {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
    ASSERT_NE(previous, nullptr);
    ASSERT_NE(staged, nullptr);
    const double times[] = {0}, values[] = {10, 20, 30};
    PhysicsQuat rotations[] = {peuler({.8, 0, 0}), peuler({0, 1.1, 0}), peuler({0, 0, -.7})};
    AnimationChannelView old_channels[3][2] = {}, new_channels[3][2] = {};
    AnimationActionState* old_actions[3];
    AnimationActionState* new_actions[3];
    AnimationActionPair pairs[3];
    AnimationChannelBlend authored = {.75, nullptr};
    for (unsigned i = 0; i < 3; i++) {
        old_channels[i][0] = {{times, values + i, nullptr, nullptr, nullptr, 1, 1, ANIMATION_NUMBER, ANIMATION_LINEAR},
                              0};
        old_channels[i][1] = {
            {times, &rotations[i].x, nullptr, nullptr, nullptr, 1, 4, ANIMATION_QUATERNION, ANIMATION_LINEAR}, 1};
        for (unsigned c = 0; c < 2; c++) {
            new_channels[i][c] = old_channels[i][c];
        }
        if (!i) {
            new_channels[i][0].blend = &authored;
        }
        old_actions[i] = animation_mixer_action(previous, {i + 1, 2, old_channels[i], 2, false});
        new_actions[i] = animation_mixer_action(staged, {i + 1, 2, new_channels[i], 2, false});
        ASSERT_NE(old_actions[i], nullptr);
        ASSERT_NE(new_actions[i], nullptr);
        old_actions[i]->weight = .2 * (i + 1);
        pairs[i] = {new_actions[i], old_actions[i]};
    }
    AnimationChannelBlend overrides[] = {{.1, nullptr}, {.5, nullptr}};
    ASSERT_TRUE(animation_action_set_blend(old_actions[0], overrides, 2));
    for (unsigned i : {1u, 2u, 0u}) {
        ASSERT_TRUE(animation_action_play(old_actions[i]));
    }
    ASSERT_TRUE(animation_mixer_update(previous, .25));
    ASSERT_TRUE(animation_action_fade(old_actions[1], 1, false));
    ASSERT_TRUE(animation_action_warp(old_actions[1], .6, 1.2, 1));
    old_actions[0]->paused = true;
    old_actions[2]->scheduled = true;
    old_actions[2]->scheduled_start = 2;
    ASSERT_TRUE(animation_mixer_update(previous, 0));
    AnimationActionSnapshot before = {};
    ASSERT_TRUE(animation_action_snapshot(old_actions[1], &before));
    ASSERT_TRUE(animation_mixer_inherit(staged, previous, pairs, 3));
    EXPECT_DOUBLE_EQ(animation_mixer_time(staged), .25);
    for (unsigned c = 0; c < 4; c++) {
        EXPECT_NEAR(target.values[1].numbers[c], source.values[1].numbers[c], 1e-12);
    }
    EXPECT_NEAR(target.values[0].numbers[0], (.15 * 10 + .4 * 20 + .6 * 30) / 1.15, 1e-12);
    EXPECT_TRUE(new_actions[0]->paused);
    EXPECT_TRUE(new_actions[2]->scheduled);
    EXPECT_DOUBLE_EQ(new_actions[2]->scheduled_start, 2);
    AnimationActionSnapshot copied = {};
    ASSERT_TRUE(animation_action_snapshot(new_actions[1], &copied));
    EXPECT_EQ(copied.identity, before.identity);
    EXPECT_DOUBLE_EQ(copied.time, before.time);
    EXPECT_DOUBLE_EQ(copied.fade.begin, before.fade.begin);
    EXPECT_DOUBLE_EQ(copied.fade.end, before.fade.end);
    EXPECT_DOUBLE_EQ(copied.warp.begin, before.warp.begin);
    EXPECT_DOUBLE_EQ(copied.warp.end, before.warp.end);
    EXPECT_TRUE(copied.fade.active);
    EXPECT_TRUE(copied.warp.active);
    AnimationActionPair duplicate[] = {pairs[0], pairs[0]};
    EXPECT_FALSE(animation_mixer_inherit(staged, previous, duplicate, 2));
    EXPECT_FALSE(animation_mixer_inherit(staged, previous, pairs, 257));
    EXPECT_FALSE(animation_mixer_inherit(previous, previous, pairs, 3));
    EXPECT_DOUBLE_EQ(animation_mixer_time(previous), .25);
    ASSERT_TRUE(animation_mixer_update(previous, .1));
    EXPECT_DOUBLE_EQ(copied.time, before.time);
    animation_mixer_destroy(staged);
    animation_mixer_destroy(previous);
}

struct AnimationTimelineTestBinding : AnimationTestBinding {
    AnimationTimelineEvent delivered[512];
    unsigned delivered_count;
    AnimationMixerState* mixer;
    AnimationActionState* release;
    bool destroy_on_event;
    static void timeline(void* owner, const AnimationTimelineEvent& event) {
        auto* binding = (AnimationTimelineTestBinding*)owner;
        if (binding->delivered_count < 512) {
            binding->delivered[binding->delivered_count++] = event;
        }
        if (binding->release) {
            auto* action = binding->release;
            binding->release = nullptr;
            EXPECT_TRUE(animation_mixer_uncache(binding->mixer, action));
        }
        if (binding->destroy_on_event) {
            binding->destroy_on_event = false;
            animation_mixer_destroy(binding->mixer);
            binding->mixer = nullptr;
        }
    }
};
struct AnimationTimelineTestOwner {
    AnimationTimelineTestBinding binding = {};
    const double times[2] = {0, 1}, values[2] = {0, 10};
    AnimationChannelView channel = {};
    ~AnimationTimelineTestOwner() {
        animation_mixer_destroy(binding.mixer);
    }
    bool start(const AnimationValue* initial = nullptr) {
        if (!binding.mixer) {
            if (initial) {
                binding.values[0] = initial[0];
                binding.values[1] = initial[1];
            } else {
                binding.values[0].type = ANIMATION_NUMBER;
                binding.values[0].count = 1;
            }
            binding.mixer = animation_mixer_create(&binding, {AnimationTestBinding::read, AnimationTestBinding::write,
                                                              nullptr, AnimationTimelineTestBinding::timeline});
        }
        return binding.mixer != nullptr;
    }
    AnimationActionState* create(const AnimationMarkerView* markers, unsigned count, uint64_t identity = 1) {
        if (!start()) {
            return nullptr;
        }
        channel = {{times, values, nullptr, nullptr, nullptr, 2, 1, ANIMATION_NUMBER, ANIMATION_LINEAR}, 0};
        return animation_mixer_action(binding.mixer, {identity, 1, &channel, 1, false, markers, count});
    }
};

TEST(AnimationCore, MarkersCopyNamesAndUseHalfOpenRepeatCrossings) {
    AnimationTimelineTestOwner owner;
    char name[] = "middle";
    AnimationMarkerView markers[] = {{"begin", 0}, {name, .25}, {"end", 1}};
    auto* action = owner.create(markers, 3);
    ASSERT_NE(action, nullptr);
    name[0] = 'X';
    markers[1].time = .9;
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .25));
    ASSERT_EQ(owner.binding.delivered_count, 1u);
    EXPECT_STREQ(owner.binding.delivered[0].marker, "middle");
    EXPECT_DOUBLE_EQ(owner.binding.delivered[0].time, .25);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[0].clip_time, .25);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[0].iteration, 0);
    EXPECT_EQ(owner.binding.delivered[0].sequence, 1u);
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, 0));
    EXPECT_EQ(owner.binding.delivered_count, 1u);
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .75));
    ASSERT_EQ(owner.binding.delivered_count, 4u);
    EXPECT_STREQ(owner.binding.delivered[1].marker, "end");
    EXPECT_STREQ(owner.binding.delivered[2].marker, "begin");
    EXPECT_STREQ(owner.binding.delivered[3].type, "loop");
    EXPECT_DOUBLE_EQ(owner.binding.delivered[1].iteration, 0);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[2].iteration, 1);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[3].time, 1);
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .25));
    ASSERT_EQ(owner.binding.delivered_count, 5u);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[4].time, 1.25);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[4].iteration, 1);
    EXPECT_EQ(owner.binding.delivered[4].sequence, 5u);
}

TEST(AnimationCore, ReverseAndPingPongMarkersRetainCrossingDirectionAndTurnEndpoints) {
    AnimationTimelineTestOwner owner;
    AnimationMarkerView markers[] = {{"begin", 0}, {"a", .25}, {"b", .75}, {"end", 1}};
    auto* action = owner.create(markers, 4);
    ASSERT_NE(action, nullptr);
    action->loop = ANIMATION_LOOP_PINGPONG;
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, 2.5));
    ASSERT_EQ(owner.binding.delivered_count, 8u);
    const char* names[] = {"a", "b", "end", "b", "a", "begin", "", "a"};
    const double times[] = {.25, .75, 1, 1.25, 1.75, 2, 2, 2.25};
    for (unsigned i = 0; i < 8; i++) {
        EXPECT_STREQ(owner.binding.delivered[i].marker, names[i]);
        EXPECT_DOUBLE_EQ(owner.binding.delivered[i].time, times[i]);
    }
    EXPECT_DOUBLE_EQ(owner.binding.delivered[3].direction, -1);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[5].direction, -1);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[7].direction, 1);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[7].iteration, 2);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[6].detail, 2);
    animation_action_reset(action);
    action->time = .2;
    action->loop_count = 0;
    action->time_scale = -1;
    owner.binding.delivered_count = 0;
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .5));
    ASSERT_EQ(owner.binding.delivered_count, 3u);
    EXPECT_STREQ(owner.binding.delivered[0].marker, "begin");
    EXPECT_NEAR(owner.binding.delivered[0].time, 2.7, 1e-12);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[0].direction, -1);
    EXPECT_STREQ(owner.binding.delivered[2].marker, "a");
    EXPECT_NEAR(owner.binding.delivered[2].time, 2.95, 1e-12);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[2].direction, 1);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[2].iteration, 1);
    animation_action_reset(action);
    action->loop = ANIMATION_LOOP_REPEAT;
    action->time = .9;
    action->loop_count = 0;
    owner.binding.delivered_count = 0;
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .8));
    ASSERT_EQ(owner.binding.delivered_count, 2u);
    EXPECT_STREQ(owner.binding.delivered[0].marker, "b");
    EXPECT_NEAR(owner.binding.delivered[0].time, 3.15, 1e-12);
    EXPECT_STREQ(owner.binding.delivered[1].marker, "a");
    EXPECT_NEAR(owner.binding.delivered[1].time, 3.65, 1e-12);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[1].direction, -1);
}

TEST(AnimationCore, ScheduledPausedAndFinishingActionsPublishExactCrossingTimes) {
    AnimationTimelineTestOwner owner;
    const AnimationMarkerView marker = {"cue", .25};
    auto* action = owner.create(&marker, 1);
    ASSERT_NE(action, nullptr);
    action->loop = ANIMATION_LOOP_ONCE;
    action->clamp = true;
    action->scheduled = true;
    action->scheduled_start = 1;
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .5));
    EXPECT_EQ(owner.binding.delivered_count, 0u);
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, 1));
    ASSERT_EQ(owner.binding.delivered_count, 1u);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[0].time, 1.25);
    action->paused = true;
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .5));
    EXPECT_EQ(owner.binding.delivered_count, 1u);
    action->paused = false;
    action->time_scale = 2;
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, 1));
    ASSERT_EQ(owner.binding.delivered_count, 2u);
    EXPECT_STREQ(owner.binding.delivered[1].type, "finished");
    EXPECT_DOUBLE_EQ(owner.binding.delivered[1].time, 2.25);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[1].clip_time, 1);
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, 1));
    EXPECT_EQ(owner.binding.delivered_count, 2u);
    // a pose seek traverses timing but emits no marker or completion records.
    animation_action_reset(action);
    ASSERT_TRUE(animation_mixer_set_time(owner.binding.mixer, 3));
    EXPECT_EQ(owner.binding.delivered_count, 2u);
}

TEST(AnimationCore, BlendedMarkerThresholdUsesNormalizedMaskedContribution) {
    AnimationTimelineTestOwner owner;
    const AnimationMarkerView marker = {"step", .25};
    auto* a = owner.create(&marker, 1);
    auto* b = owner.create(&marker, 1, 2);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    a->weight = b->weight = .5;
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_action_play(b));
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .25));
    EXPECT_EQ(owner.binding.delivered_count, 0u);
    animation_action_reset(a);
    animation_action_reset(b);
    a->weight = 2;
    b->weight = 1;
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .25));
    ASSERT_EQ(owner.binding.delivered_count, 1u);
    EXPECT_EQ(owner.binding.delivered[0].action, a->identity);
    EXPECT_NEAR(owner.binding.delivered[0].weight, 2.0 / 3, 1e-12);
    animation_action_reset(a);
    animation_action_reset(b);
    const AnimationChannelBlend masked = {0};
    ASSERT_TRUE(animation_action_set_blend(a, &masked, 1));
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .25));
    ASSERT_EQ(owner.binding.delivered_count, 2u);
    EXPECT_EQ(owner.binding.delivered[1].action, b->identity);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[1].weight, 1);
}

TEST(AnimationCore, MarkerAdmissionAndQueueOverflowRetainThePriorClockAndPose) {
    AnimationTimelineTestOwner owner;
    AnimationMarkerView markers[ANIMATION_MARKER_LIMIT] = {};
    char names[ANIMATION_MARKER_LIMIT][16];
    for (unsigned i = 0; i < ANIMATION_MARKER_LIMIT; i++) {
        str_uint64_decimal_write(names[i], i);
        names[i][str_uint64_decimal_len(i)] = 0;
        markers[i] = {names[i], (i + 1.0) / (ANIMATION_MARKER_LIMIT + 1)};
    }
    auto* action = owner.create(markers, ANIMATION_MARKER_LIMIT);
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    EXPECT_FALSE(animation_mixer_update(owner.binding.mixer, 5));
    EXPECT_DOUBLE_EQ(animation_mixer_time(owner.binding.mixer), 0);
    EXPECT_DOUBLE_EQ(action->time, 0);
    EXPECT_DOUBLE_EQ(action->loop_count, -1);
    EXPECT_EQ(owner.binding.writes, 0u);
    EXPECT_EQ(owner.binding.delivered_count, 0u);
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .25));
    EXPECT_EQ(owner.binding.delivered_count, 16u);
    EXPECT_FALSE(animation_mixer_set_time(owner.binding.mixer, 5, true));
    EXPECT_DOUBLE_EQ(animation_mixer_time(owner.binding.mixer), .25);
    EXPECT_DOUBLE_EQ(action->time, .25);
    EXPECT_EQ(owner.binding.delivered_count, 16u);
    AnimationMarkerView invalid[] = {{"same", .25}, {"same", .5}};
    EXPECT_EQ(owner.create(invalid, 2, 2), nullptr);
    invalid[1] = {"other", .1};
    EXPECT_EQ(owner.create(invalid, 2, 2), nullptr);
    for (const auto& marker :
         {AnimationMarkerView{"", .25}, AnimationMarkerView{"bad", NAN}, AnimationMarkerView{"bad", 2},
          AnimationMarkerView{"bad", -.1}, AnimationMarkerView{"bad", .25, 2}, AnimationMarkerView{"bad", .25, NAN}}) {
        EXPECT_EQ(owner.create(&marker, 1, 2), nullptr);
    }
    EXPECT_EQ(owner.create(nullptr, 1, 2), nullptr);
    EXPECT_EQ(owner.create(markers, ANIMATION_MARKER_LIMIT + 1, 2), nullptr);
    auto* next = owner.create(markers, 1, 2);
    ASSERT_NE(next, nullptr);
    EXPECT_EQ(next->identity, 2u);
}

TEST(AnimationCore, CompatibleMarkerEditsKeepSequenceAndDoNotReplayOldCrossings) {
    AnimationTimelineTestOwner source, target;
    const AnimationMarkerView before = {"old", .25}, after = {"new", .75};
    auto* a = source.create(&before, 1);
    auto* b = target.create(&after, 1);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_mixer_update(source.binding.mixer, .25));
    const AnimationActionPair pair = {b, a};
    ASSERT_TRUE(animation_mixer_inherit(target.binding.mixer, source.binding.mixer, &pair, 1));
    EXPECT_EQ(target.binding.delivered_count, 0u);
    ASSERT_TRUE(animation_mixer_update(target.binding.mixer, .5));
    ASSERT_EQ(target.binding.delivered_count, 1u);
    EXPECT_EQ(target.binding.delivered[0].sequence, 2u);
    EXPECT_DOUBLE_EQ(target.binding.delivered[0].time, .75);
    EXPECT_STREQ(target.binding.delivered[0].marker, "new");
    EXPECT_DOUBLE_EQ(a->time, .25);
}

TEST(AnimationCore, CopiedMarkerRecordsSurviveActionReleaseAndDeferredMixerDestruction) {
    const AnimationMarkerView markers[] = {{"first", .25}, {"second", .75}};
    for (bool destroy : {false, true}) {
        AnimationTimelineTestOwner owner;
        auto* action = owner.create(markers, 2);
        ASSERT_NE(action, nullptr);
        ASSERT_TRUE(animation_action_play(action));
        owner.binding.release = action;
        owner.binding.destroy_on_event = destroy;
        ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, 1));
        ASSERT_EQ(owner.binding.delivered_count, destroy ? 1u : 3u);
        EXPECT_STREQ(owner.binding.delivered[0].marker, "first");
        if (!destroy) {
            EXPECT_STREQ(owner.binding.delivered[1].marker, "second");
            EXPECT_DOUBLE_EQ(owner.binding.delivered[1].time, .75);
        }
    }
}

TEST(AnimationCore, CrossfadeMarkerSelectionUsesCrossingWeightsAcrossUpdatePartitions) {
    for (bool partition : {false, true}) {
        AnimationTimelineTestOwner owner;
        const AnimationMarkerView markers[] = {{"early", .25}, {"late", .75}};
        auto* from = owner.create(markers, 2);
        auto* to = owner.create(markers, 2, 2);
        ASSERT_NE(from, nullptr);
        ASSERT_NE(to, nullptr);
        ASSERT_TRUE(animation_action_play(from));
        ASSERT_TRUE(animation_action_play(to));
        ASSERT_TRUE(animation_action_crossfade(from, to, 1, false));
        if (partition) {
            ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .5));
        }
        ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, partition ? .5 : 1));
        ASSERT_EQ(owner.binding.delivered_count, 4u);
        EXPECT_EQ(owner.binding.delivered[0].action, from->identity);
        EXPECT_STREQ(owner.binding.delivered[0].marker, "early");
        EXPECT_DOUBLE_EQ(owner.binding.delivered[0].time, .25);
        EXPECT_DOUBLE_EQ(owner.binding.delivered[0].weight, .75);
        EXPECT_EQ(owner.binding.delivered[1].action, to->identity);
        EXPECT_STREQ(owner.binding.delivered[1].marker, "late");
        EXPECT_DOUBLE_EQ(owner.binding.delivered[1].time, .75);
        EXPECT_DOUBLE_EQ(owner.binding.delivered[1].weight, .75);
    }
}

TEST(AnimationCore, TimelineRecordsFollowCrossingOrderAndSignedMixerTime) {
    AnimationTimelineTestOwner owner;
    const AnimationMarkerView late = {"late", .75, 0}, early = {"early", .25, 0};
    auto* a = owner.create(&late, 1);
    auto* b = owner.create(&early, 1, 2);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_action_play(b));
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, 1));
    ASSERT_EQ(owner.binding.delivered_count, 4u);
    EXPECT_STREQ(owner.binding.delivered[0].marker, "early");
    EXPECT_STREQ(owner.binding.delivered[1].marker, "late");
    EXPECT_EQ(owner.binding.delivered[0].sequence, 1u);
    EXPECT_EQ(owner.binding.delivered[1].sequence, 2u);
    ASSERT_TRUE(animation_action_stop(a));
    animation_action_reset(b);
    b->time_scale = -1;
    ASSERT_TRUE(animation_mixer_time_scale(owner.binding.mixer, -2));
    owner.binding.delivered_count = 0;
    ASSERT_TRUE(animation_mixer_update(owner.binding.mixer, .4));
    ASSERT_EQ(owner.binding.delivered_count, 1u);
    EXPECT_NEAR(owner.binding.delivered[0].time, .75, 1e-12);
    EXPECT_DOUBLE_EQ(owner.binding.delivered[0].direction, 1);
    EXPECT_EQ(owner.binding.delivered[0].sequence, 5u);
}

struct AnimationRootTestOwner {
    AnimationTestBinding binding = {};
    AnimationMixerState* mixer = nullptr;
    const double times[3] = {0, .5, 1};
    const double values[9] = {10, 20, 30, 11, 22, 29, 12, 24, 28};
    AnimationChannelView channels[4] = {};
    ~AnimationRootTestOwner() {
        animation_mixer_destroy(mixer);
    }
    AnimationActionState* create(unsigned identity = 1, const double* samples = nullptr, bool root = true,
                                 const AnimationTrackView* custom = nullptr) {
        if (!identity || identity > 4) {
            return nullptr;
        }
        if (!mixer) {
            binding.values[0] = {{7, 8, 9}, {}, 3, ANIMATION_VECTOR};
            mixer =
                animation_mixer_create(&binding, {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
        }
        auto* channel = channels + identity - 1;
        *channel = {
            {times, samples ? samples : values, nullptr, nullptr, nullptr, 3, 3, ANIMATION_VECTOR, ANIMATION_LINEAR},
            0,
            nullptr,
            root};
        if (custom) {
            channel->track = *custom;
        }
        return animation_mixer_action(mixer, {identity, 1, channel, 1, false});
    }
    AnimationRootMotion read() {
        AnimationRootMotion result = {};
        EXPECT_TRUE(animation_mixer_root_motion(mixer, 0, &result));
        return result;
    }
};

TEST(AnimationCore, RootTranslationSeparatesPoseAndCopiesRepeatTotalsWithoutConsumingReads) {
    AnimationRootTestOwner owner;
    auto* action = owner.create();
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, 2.25));
    auto motion = owner.read();
    EXPECT_DOUBLE_EQ(motion.delta[0], 4.5);
    EXPECT_DOUBLE_EQ(motion.delta[1], 9);
    EXPECT_DOUBLE_EQ(motion.delta[2], -4.5);
    EXPECT_DOUBLE_EQ(motion.total[0], 4.5);
    EXPECT_DOUBLE_EQ(owner.binding.values[0].numbers[0], 7);
    EXPECT_EQ(owner.binding.writes, 0u);
    EXPECT_DOUBLE_EQ(action->time, .25);
    EXPECT_EQ(owner.read().sequence, motion.sequence);
    EXPECT_DOUBLE_EQ(owner.read().delta[0], motion.delta[0]);
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .25));
    EXPECT_DOUBLE_EQ(owner.read().delta[0], .5);
    EXPECT_DOUBLE_EQ(owner.read().total[0], 5);
    EXPECT_DOUBLE_EQ(motion.total[0], 4.5);
    ASSERT_TRUE(animation_mixer_update(owner.mixer, 0));
    EXPECT_DOUBLE_EQ(owner.read().delta[0], 0);
    EXPECT_DOUBLE_EQ(owner.read().total[0], 5);
    AnimationRootMotion retained = {};
    retained.epoch = 42;
    EXPECT_FALSE(animation_mixer_root_motion(owner.mixer, 99, &retained));
    EXPECT_EQ(retained.epoch, 42u);
}

TEST(AnimationCore, RootTranslationUsesTheSameReversePingPongAndFiniteTraversalAsCues) {
    for (AnimationLoopMode loop : {ANIMATION_LOOP_ONCE, ANIMATION_LOOP_REPEAT, ANIMATION_LOOP_PINGPONG}) {
        AnimationRootTestOwner owner;
        auto* action = owner.create();
        ASSERT_NE(action, nullptr);
        action->loop = loop;
        action->clamp = true;
        ASSERT_TRUE(animation_action_play(action));
        ASSERT_TRUE(animation_mixer_update(owner.mixer, 2.5));
        EXPECT_DOUBLE_EQ(owner.read().delta[0], loop == ANIMATION_LOOP_ONCE     ? 2
                                                : loop == ANIMATION_LOOP_REPEAT ? 5
                                                                                : 1);
    }
    AnimationRootTestOwner reverse;
    auto* action = reverse.create();
    ASSERT_NE(action, nullptr);
    action->time_scale = -1;
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(reverse.mixer, .25));
    EXPECT_DOUBLE_EQ(reverse.read().delta[0], -.5);
    EXPECT_DOUBLE_EQ(action->time, .75);
    ASSERT_TRUE(animation_mixer_update(reverse.mixer, 1));
    EXPECT_DOUBLE_EQ(reverse.read().delta[0], -2);
    EXPECT_DOUBLE_EQ(reverse.read().total[0], -2.5);
    AnimationRootTestOwner finite;
    action = finite.create();
    ASSERT_NE(action, nullptr);
    action->repetitions = 2;
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(finite.mixer, 5));
    EXPECT_DOUBLE_EQ(finite.read().delta[0], 4);
    EXPECT_FALSE(action->enabled);
    ASSERT_TRUE(animation_mixer_update(finite.mixer, .5));
    EXPECT_DOUBLE_EQ(finite.read().delta[0], 0);
    EXPECT_DOUBLE_EQ(finite.read().total[0], 4);
}

TEST(AnimationCore, RootTranslationMasksNormalizeWithPausedAndScheduledContributors) {
    AnimationRootTestOwner owner;
    const double fast[9] = {0, 0, 0, 3, 0, 0, 6, 0, 0};
    auto* slow = owner.create();
    auto* quick = owner.create(2, fast);
    ASSERT_NE(slow, nullptr);
    ASSERT_NE(quick, nullptr);
    const AnimationChannelBlend mask = {.5};
    ASSERT_TRUE(animation_action_set_blend(slow, &mask, 1));
    ASSERT_TRUE(animation_action_play(slow));
    ASSERT_TRUE(animation_action_play(quick));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .5));
    EXPECT_NEAR(owner.read().delta[0], 7.0 / 3, 1e-12);
    quick->paused = true;
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .25));
    EXPECT_NEAR(owner.read().delta[0], 1.0 / 6, 1e-12);
    ASSERT_TRUE(animation_action_stop(quick));
    slow->scheduled = true;
    slow->scheduled_start = 2;
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .5));
    EXPECT_DOUBLE_EQ(owner.read().delta[0], 0);
    ASSERT_TRUE(animation_mixer_update(owner.mixer, 1));
    EXPECT_DOUBLE_EQ(owner.read().delta[0], .25);
}

TEST(AnimationCore, RootTranslationRejectsMixedRolesAndTraversalOverflowBeforeClocksOrWrites) {
    AnimationRootTestOwner owner;
    auto* action = owner.create();
    ASSERT_NE(action, nullptr);
    EXPECT_EQ(owner.create(2, nullptr, false), nullptr);
    AnimationChannelView invalid[] = {owner.channels[0], owner.channels[0]};
    EXPECT_EQ(animation_mixer_action(owner.mixer, {3, 1, invalid, 2, false}), nullptr);
    EXPECT_EQ(animation_mixer_action(owner.mixer, {3, 1, invalid, 1, true}), nullptr);
    invalid[0].track.type = ANIMATION_COLOR;
    EXPECT_EQ(animation_mixer_action(owner.mixer, {3, 1, invalid, 1, false}), nullptr);
    ASSERT_TRUE(animation_action_play(action));
    const auto before = owner.read();
    EXPECT_FALSE(animation_mixer_update(owner.mixer, 300));
    EXPECT_DOUBLE_EQ(action->time, 0);
    EXPECT_DOUBLE_EQ(animation_mixer_time(owner.mixer), 0);
    EXPECT_EQ(owner.binding.writes, 0u);
    EXPECT_EQ(owner.read().sequence, before.sequence);
    EXPECT_DOUBLE_EQ(owner.read().total[0], 0);
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .25));
    EXPECT_DOUBLE_EQ(owner.read().total[0], .5);
}

TEST(AnimationCore, RootTranslationPoseSeekStartsANewEpochWithoutExtractingSkippedMotion) {
    AnimationRootTestOwner owner;
    auto* action = owner.create();
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .25));
    const auto before = owner.read();
    ASSERT_TRUE(animation_mixer_set_time(owner.mixer, 300.5));
    EXPECT_EQ(owner.read().epoch, before.epoch + 1);
    EXPECT_DOUBLE_EQ(owner.read().delta[0], 0);
    EXPECT_DOUBLE_EQ(owner.read().total[0], 0);
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .25));
    EXPECT_DOUBLE_EQ(owner.read().delta[0], .5);
    EXPECT_DOUBLE_EQ(owner.read().total[0], .5);
    ASSERT_TRUE(animation_mixer_update(owner.mixer, 1, false, false));
    EXPECT_DOUBLE_EQ(owner.read().delta[0], 0);
    EXPECT_DOUBLE_EQ(owner.read().total[0], .5);
}

TEST(AnimationCore, RootTranslationInheritanceKeepsTotalsAndInvalidatesChangedRootSources) {
    AnimationRootTestOwner source, target;
    auto* a = source.create();
    auto* b = target.create();
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_mixer_update(source.mixer, .25));
    const auto before = source.read();
    const AnimationActionPair pair = {b, a};
    ASSERT_TRUE(animation_mixer_inherit(target.mixer, source.mixer, &pair, 1));
    EXPECT_DOUBLE_EQ(target.read().total[0], .5);
    EXPECT_DOUBLE_EQ(target.read().delta[0], 0);
    EXPECT_EQ(target.read().epoch, before.epoch);
    ASSERT_TRUE(animation_mixer_update(target.mixer, .25));
    EXPECT_DOUBLE_EQ(target.read().total[0], 1);
    EXPECT_DOUBLE_EQ(source.read().total[0], .5);
    AnimationRootTestOwner changed;
    ASSERT_NE(changed.create(), nullptr);
    ASSERT_TRUE(animation_mixer_inherit(changed.mixer, source.mixer, nullptr, 0));
    EXPECT_EQ(changed.read().epoch, before.epoch + 1);
    EXPECT_DOUBLE_EQ(changed.read().total[0], 0);
}

TEST(AnimationCore, RootTranslationUsesSharedCubicSamplingAndDropsOnlyTheRepeatReset) {
    AnimationRootTestOwner owner;
    const double times[] = {0, 1}, values[] = {0, 0, 0, 1, 0, 0}, tangents[6] = {};
    const AnimationTrackView track = {times, values, nullptr,          tangents,         tangents,
                                      2,     3,      ANIMATION_VECTOR, ANIMATION_HERMITE};
    auto* action = owner.create(1, nullptr, true, &track);
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .25));
    EXPECT_DOUBLE_EQ(owner.read().delta[0], .15625);
    ASSERT_TRUE(animation_mixer_update(owner.mixer, 1));
    EXPECT_DOUBLE_EQ(owner.read().delta[0], 1);
    EXPECT_DOUBLE_EQ(owner.read().total[0], 1.15625);
}

TEST(AnimationCore, RootTranslationRejectsDifferenceAndTotalOverflowBeforePublication) {
    const double times[] = {0, 1};
    for (bool total : {false, true}) {
        AnimationRootTestOwner owner;
        const double values[] = {total ? 0 : -1.5e308, 0, 0, 1.5e308, 0, 0};
        const AnimationTrackView track = {times, values, nullptr,          nullptr,         nullptr,
                                          2,     3,      ANIMATION_VECTOR, ANIMATION_LINEAR};
        auto* action = owner.create(1, nullptr, true, &track);
        ASSERT_NE(action, nullptr);
        ASSERT_TRUE(animation_action_play(action));
        if (total) {
            ASSERT_TRUE(animation_mixer_update(owner.mixer, 1));
            EXPECT_DOUBLE_EQ(owner.read().total[0], 1.5e308);
        }
        const auto before = owner.read();
        double clock = animation_mixer_time(owner.mixer);
        EXPECT_FALSE(animation_mixer_update(owner.mixer, 1));
        EXPECT_DOUBLE_EQ(animation_mixer_time(owner.mixer), clock);
        EXPECT_EQ(owner.read().sequence, before.sequence);
        EXPECT_DOUBLE_EQ(owner.read().total[0], before.total[0]);
        EXPECT_DOUBLE_EQ(owner.read().delta[0], before.delta[0]);
        EXPECT_EQ(owner.binding.writes, 0u);
        EXPECT_DOUBLE_EQ(owner.binding.values[0].numbers[0], 7);
    }
}

TEST(AnimationCore, RootTranslationSourcesNormalizeIndependentlyAndKeepCompatibleTotalsAcrossEpochs) {
    AnimationRootTestOwner source, target;
    auto* a = source.create();
    auto* next = target.create();
    ASSERT_NE(a, nullptr);
    ASSERT_NE(next, nullptr);
    source.binding.values[1] = source.binding.values[0];
    AnimationChannelView independent = source.channels[0];
    independent.property = 1;
    auto* b = animation_mixer_action(source.mixer, {2, 1, &independent, 1, false});
    ASSERT_NE(b, nullptr);
    b->weight = .25;
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_action_play(b));
    ASSERT_TRUE(animation_mixer_update(source.mixer, .25));
    AnimationRootMotion other = {};
    ASSERT_TRUE(animation_mixer_root_motion(source.mixer, 1, &other));
    EXPECT_DOUBLE_EQ(other.delta[0], .125);
    EXPECT_DOUBLE_EQ(source.read().delta[0], .5);
    const auto before = source.read();
    const AnimationActionPair pair = {next, a};
    ASSERT_TRUE(animation_mixer_inherit(target.mixer, source.mixer, &pair, 1));
    EXPECT_EQ(target.read().epoch, before.epoch + 1);
    EXPECT_DOUBLE_EQ(target.read().total[0], .5);
    EXPECT_DOUBLE_EQ(target.read().delta[0], 0);
    EXPECT_FALSE(animation_mixer_root_motion(target.mixer, 1, &other));
    EXPECT_DOUBLE_EQ(source.read().total[0], .5);
}

TEST(AnimationCore, RootSourceEvictionAndRecreationChangeTheEpochBeforeTotalsCanBeReused) {
    AnimationRootTestOwner owner;
    auto* action = owner.create();
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .5));
    auto before = owner.read();
    ASSERT_TRUE(animation_mixer_uncache(owner.mixer, action));
    auto* replacement = owner.create();
    ASSERT_NE(replacement, nullptr);
    EXPECT_GT(owner.read().epoch, before.epoch);
    EXPECT_DOUBLE_EQ(owner.read().total[0], 0);
    ASSERT_TRUE(animation_action_play(replacement));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .25));
    EXPECT_DOUBLE_EQ(owner.read().total[0], .5);
}

TEST(AnimationCore, CommandClonePublishesWeightsAndPhasesAgainstTheCapturedBaseWithoutChangingTheSource) {
    AnimationRootTestOwner source;
    auto* action = source.create(1, nullptr, false);
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(source.mixer, .5));
    EXPECT_DOUBLE_EQ(source.binding.values[0].numbers[0], 11);
    AnimationTestBinding binding = source.binding;
    binding.writes = 0;
    struct Stage {
        AnimationMixerState* mixer = nullptr;
        ~Stage() {
            animation_mixer_destroy(mixer);
        }
    } stage;
    stage.mixer = animation_mixer_clone(source.mixer, &binding,
                                        {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
    ASSERT_NE(stage.mixer, nullptr);
    AnimationCommand commands[3] = {};
    commands[0].kind = ANIMATION_COMMAND_WEIGHT;
    commands[0].action = action->identity;
    commands[0].value = .5;
    commands[1].kind = ANIMATION_COMMAND_PHASE;
    commands[1].action = action->identity;
    commands[1].value = .25;
    commands[2].kind = ANIMATION_COMMAND_MASK;
    commands[2].action = action->identity;
    commands[2].channel = 0;
    commands[2].value = .5;
    ASSERT_TRUE(animation_mixer_commands(stage.mixer, commands, 3));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 7.875);
    EXPECT_DOUBLE_EQ(animation_mixer_find_action(stage.mixer, action->identity)->time, .25);
    EXPECT_DOUBLE_EQ(animation_mixer_time(stage.mixer), .5);
    EXPECT_DOUBLE_EQ(source.binding.values[0].numbers[0], 11);
    EXPECT_DOUBLE_EQ(action->time, .5);
    EXPECT_DOUBLE_EQ(action->weight, 1);
}

TEST(AnimationCore, CommandCloneRetainsRootTotalsAndDoesNotExtractPhaseJumpsOrMutateRejectedSources) {
    AnimationRootTestOwner source;
    auto* action = source.create();
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(source.mixer, .25));
    auto before = source.read();
    AnimationTestBinding binding = source.binding;
    struct Stage {
        AnimationMixerState* mixer = nullptr;
        ~Stage() {
            animation_mixer_destroy(mixer);
        }
    } stage;
    stage.mixer = animation_mixer_clone(source.mixer, &binding,
                                        {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
    ASSERT_NE(stage.mixer, nullptr);
    AnimationCommand phase = {};
    phase.kind = ANIMATION_COMMAND_PHASE;
    phase.action = action->identity;
    phase.value = .75;
    ASSERT_TRUE(animation_mixer_commands(stage.mixer, &phase, 1));
    AnimationRootMotion motion = {};
    ASSERT_TRUE(animation_mixer_root_motion(stage.mixer, 0, &motion));
    EXPECT_EQ(motion.epoch, before.epoch);
    EXPECT_DOUBLE_EQ(motion.total[0], .5);
    EXPECT_DOUBLE_EQ(motion.delta[0], 0);
    ASSERT_TRUE(animation_mixer_update(stage.mixer, .125));
    ASSERT_TRUE(animation_mixer_root_motion(stage.mixer, 0, &motion));
    EXPECT_DOUBLE_EQ(motion.total[0], .75);
    AnimationCommand invalid[2] = {};
    invalid[0].kind = ANIMATION_COMMAND_WEIGHT;
    invalid[0].action = action->identity;
    invalid[0].value = .25;
    invalid[1].kind = ANIMATION_COMMAND_PHASE;
    invalid[1].action = action->identity;
    invalid[1].value = 2;
    EXPECT_FALSE(animation_mixer_commands(stage.mixer, invalid, 2));
    EXPECT_DOUBLE_EQ(source.read().total[0], .5);
    EXPECT_EQ(source.read().sequence, before.sequence);
    EXPECT_DOUBLE_EQ(action->weight, 1);
    EXPECT_DOUBLE_EQ(action->time, .25);
}

TEST(AnimationCore, CommandCloneCopiesMarkerCachesAndAdmitsFutureCueWorkWithoutPublishingIt) {
    AnimationTimelineTestOwner source;
    AnimationMarkerView marker = {"footstep", .75};
    auto* action = source.create(&marker, 1);
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(source.binding.mixer, .5));
    AnimationTimelineTestBinding binding = {};
    binding.values[0] = source.binding.values[0];
    struct Stage {
        AnimationMixerState* mixer = nullptr;
        ~Stage() {
            animation_mixer_destroy(mixer);
        }
    } stage;
    stage.mixer = animation_mixer_clone(
        source.binding.mixer, &binding,
        {AnimationTestBinding::read, AnimationTestBinding::write, nullptr, AnimationTimelineTestBinding::timeline});
    ASSERT_NE(stage.mixer, nullptr);
    binding.mixer = stage.mixer;
    EXPECT_FALSE(animation_mixer_admit(stage.mixer, 300));
    EXPECT_DOUBLE_EQ(animation_mixer_time(stage.mixer), .5);
    EXPECT_EQ(binding.delivered_count, 0u);
    ASSERT_TRUE(animation_mixer_uncache(source.binding.mixer, action));
    ASSERT_TRUE(animation_mixer_update(stage.mixer, .3));
    ASSERT_EQ(binding.delivered_count, 1u);
    EXPECT_STREQ(binding.delivered[0].marker, "footstep");
    EXPECT_DOUBLE_EQ(binding.delivered[0].time, .75);
    EXPECT_EQ(source.binding.delivered_count, 0u);
}

TEST(AnimationCore, CommandCloneExecutesCrossfadeWarpRatePauseResetAndStopUsingTheSharedKernels) {
    AnimationRootTestOwner source;
    const double other_values[] = {20, 0, 0, 22, 0, 0, 24, 0, 0};
    auto* a = source.create(1, nullptr, false);
    auto* b = source.create(2, other_values, false);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_mixer_update(source.mixer, .5));
    AnimationTestBinding binding = source.binding;
    struct Stage {
        AnimationMixerState* mixer = nullptr;
        ~Stage() {
            animation_mixer_destroy(mixer);
        }
    } stage;
    stage.mixer = animation_mixer_clone(source.mixer, &binding,
                                        {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
    ASSERT_NE(stage.mixer, nullptr);
    AnimationCommand cross = {};
    cross.kind = ANIMATION_COMMAND_CROSSFADE;
    cross.action = a->identity;
    cross.other = b->identity;
    cross.duration = .5;
    cross.reset = cross.warp = true;
    ASSERT_TRUE(animation_mixer_commands(stage.mixer, &cross, 1));
    ASSERT_TRUE(animation_mixer_update(stage.mixer, .25));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 16.25);
    AnimationCommand controls[3] = {};
    controls[0].kind = ANIMATION_COMMAND_RATE;
    controls[0].action = b->identity;
    controls[0].value = 2;
    controls[1].kind = ANIMATION_COMMAND_PAUSE;
    controls[1].action = a->identity;
    controls[1].paused = true;
    controls[2].kind = ANIMATION_COMMAND_WARP;
    controls[2].action = b->identity;
    controls[2].value = 2;
    controls[2].second = 0;
    controls[2].duration = .5;
    ASSERT_TRUE(animation_mixer_commands(stage.mixer, controls, 3));
    ASSERT_TRUE(animation_mixer_update(stage.mixer, .25));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 22);
    EXPECT_DOUBLE_EQ(animation_mixer_find_action(stage.mixer, a->identity)->time, .75);
    AnimationCommand end[5] = {};
    end[0].kind = ANIMATION_COMMAND_STOP;
    end[0].action = b->identity;
    end[1].kind = ANIMATION_COMMAND_RESET;
    end[1].action = a->identity;
    end[2].kind = ANIMATION_COMMAND_FADE;
    end[2].action = a->identity;
    end[2].fade_in = true;
    end[3].kind = ANIMATION_COMMAND_STOP;
    end[3].action = a->identity;
    end[4].kind = ANIMATION_COMMAND_PLAY;
    end[4].action = a->identity;
    end[4].reset = true;
    ASSERT_TRUE(animation_mixer_commands(stage.mixer, end, 5));
    EXPECT_DOUBLE_EQ(binding.values[0].numbers[0], 10);
    EXPECT_TRUE(animation_mixer_find_action(stage.mixer, a->identity)->active);
    EXPECT_FALSE(animation_mixer_find_action(stage.mixer, b->identity)->active);
    EXPECT_DOUBLE_EQ(a->time, .5);
    EXPECT_FALSE(a->fade.active);
    EXPECT_FALSE(b->active);
}

struct AnimationRotationRootOwner : AnimationRootTestOwner {
    const double rotations[12] = {
        0, 0, 0, 1, 0, .3826834323650898, 0, .9238795325112867, 0, .7071067811865475, 0, .7071067811865476};
    AnimationRotationRootOwner() {
        binding.values[0] = {{0, 0, 0, 1}, {}, 4, ANIMATION_QUATERNION};
        mixer = animation_mixer_create(&binding, {AnimationTestBinding::read, AnimationTestBinding::write, nullptr});
    }
    AnimationActionState* turn(unsigned identity = 1, const double* samples = nullptr) {
        AnimationTrackView track = {times, samples ? samples : rotations, nullptr,         nullptr, nullptr, 3,
                                    4,     ANIMATION_QUATERNION,          ANIMATION_LINEAR};
        return create(identity, nullptr, true, &track);
    }
};

TEST(AnimationCore, RootRotationKeepsTheVisualPoseAndComposesRepeatTurnsWithoutResetJumps) {
    AnimationRotationRootOwner owner;
    auto* action = owner.turn();
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, 2.5));
    auto motion = owner.read();
    double matrix[16];
    ASSERT_TRUE(animation_quaternion_matrix(motion.total, matrix));
    EXPECT_NEAR(matrix[0], -sqrt(.5), 1e-12);
    EXPECT_NEAR(matrix[2], -sqrt(.5), 1e-12);
    EXPECT_DOUBLE_EQ(owner.binding.values[0].numbers[3], 1);
    EXPECT_EQ(owner.binding.writes, 0u);
    EXPECT_DOUBLE_EQ(action->time, .5);
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .5));
    ASSERT_TRUE(animation_quaternion_matrix(owner.read().total, matrix));
    EXPECT_NEAR(matrix[0], 0, 1e-12);
    EXPECT_NEAR(matrix[2], -1, 1e-12);
}

static void expect_root_orientation(const AnimationRootMotion& motion, PhysicsQuat expected, bool cumulative = true) {
    EXPECT_EQ(motion.type, ANIMATION_QUATERNION);
    EXPECT_EQ(motion.count, 4u);
    double matrix[16];
    ASSERT_TRUE(animation_quaternion_matrix(cumulative ? motion.total : motion.delta, matrix));
    for (unsigned column = 0; column < 3; column++) {
        PhysicsVec axis = prot(expected, pbase(column));
        for (unsigned row = 0; row < 3; row++) {
            EXPECT_NEAR(matrix[row * 4 + column], paxis(axis, row), 1e-11);
        }
    }
}

TEST(AnimationCore, RootRotationUsesParentFrameOrderWithNonidentityAndChangingAxes) {
    AnimationRotationRootOwner owner;
    const double half = sqrt(.5);
    const double samples[] = {0, 0, half, half, 0, half, 0, half, half, 0, 0, half};
    owner.binding.values[0].numbers[2] = half;
    owner.binding.values[0].numbers[3] = half;
    auto* action = owner.turn(1, samples);
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .5));
    PhysicsQuat inverse_start = {0, 0, -half, half};
    expect_root_orientation(owner.read(), pqmul({0, half, 0, half}, inverse_start));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .5));
    expect_root_orientation(owner.read(), pqmul({half, 0, 0, half}, inverse_start));
    expect_root_orientation(owner.read(), pqmul({half, 0, 0, half}, {0, -half, 0, half}), false);
    EXPECT_EQ(owner.binding.writes, 0u);
    EXPECT_DOUBLE_EQ(owner.binding.values[0].numbers[2], half);
}

TEST(AnimationCore, RootRotationUsesReversePingPongFiniteAndSilentSeekIntervals) {
    for (AnimationLoopMode loop : {ANIMATION_LOOP_ONCE, ANIMATION_LOOP_REPEAT, ANIMATION_LOOP_PINGPONG}) {
        AnimationRotationRootOwner owner;
        auto* action = owner.turn();
        ASSERT_NE(action, nullptr);
        action->loop = loop;
        action->clamp = true;
        ASSERT_TRUE(animation_action_play(action));
        ASSERT_TRUE(animation_mixer_update(owner.mixer, 2.5));
        double angle = loop == ANIMATION_LOOP_ONCE ? 90 : loop == ANIMATION_LOOP_REPEAT ? 225 : 45;
        expect_root_orientation(owner.read(), peuler({0, angle * acos(-1.0) / 180, 0}));
    }
    AnimationRotationRootOwner reverse;
    auto* action = reverse.turn();
    ASSERT_NE(action, nullptr);
    action->time_scale = -1;
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(reverse.mixer, 1.25));
    expect_root_orientation(reverse.read(), peuler({0, -5 * acos(-1.0) / 8, 0}));
    auto before = reverse.read();
    ASSERT_TRUE(animation_mixer_set_time(reverse.mixer, 300.5));
    EXPECT_GT(reverse.read().epoch, before.epoch);
    expect_root_orientation(reverse.read(), {0, 0, 0, 1});
    expect_root_orientation(reverse.read(), {0, 0, 0, 1}, false);
    AnimationRotationRootOwner finite;
    action = finite.turn();
    ASSERT_NE(action, nullptr);
    action->repetitions = 2;
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(animation_mixer_update(finite.mixer, 5));
    expect_root_orientation(finite.read(), peuler({0, acos(-1.0), 0}));
    ASSERT_TRUE(animation_mixer_update(finite.mixer, .5));
    expect_root_orientation(finite.read(), {0, 0, 0, 1}, false);
    expect_root_orientation(finite.read(), peuler({0, acos(-1.0), 0}));
}

TEST(AnimationCore, RootRotationNormalizesMaskedPausedAndScheduledContributions) {
    AnimationRotationRootOwner owner;
    const double fast[] = {0, 0, 0, 1, 0, sqrt(.5), 0, sqrt(.5), 0, 1, 0, 0};
    auto* slow = owner.turn();
    auto* quick = owner.turn(2, fast);
    ASSERT_NE(slow, nullptr);
    ASSERT_NE(quick, nullptr);
    const AnimationChannelBlend mask = {.5};
    ASSERT_TRUE(animation_action_set_blend(slow, &mask, 1));
    ASSERT_TRUE(animation_action_play(slow));
    ASSERT_TRUE(animation_action_play(quick));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .5));
    expect_root_orientation(owner.read(), peuler({0, 75 * acos(-1.0) / 180, 0}), false);
    quick->paused = true;
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .25));
    expect_root_orientation(owner.read(), peuler({0, 7.5 * acos(-1.0) / 180, 0}), false);
    ASSERT_TRUE(animation_action_stop(quick));
    slow->scheduled = true;
    slow->scheduled_start = 3;
    ASSERT_TRUE(animation_mixer_update(owner.mixer, .5));
    expect_root_orientation(owner.read(), {0, 0, 0, 1}, false);
}

TEST(AnimationCore, RootRotationRetainsCompatibleTotalsAndRejectsRolesOrWorkBeforePublication) {
    AnimationRotationRootOwner source, target;
    auto* original = source.turn();
    auto* replacement = target.turn();
    ASSERT_NE(original, nullptr);
    ASSERT_NE(replacement, nullptr);
    ASSERT_TRUE(animation_action_play(original));
    ASSERT_TRUE(animation_mixer_update(source.mixer, .5));
    auto before = source.read();
    const AnimationActionPair pair = {replacement, original};
    ASSERT_TRUE(animation_mixer_inherit(target.mixer, source.mixer, &pair, 1));
    EXPECT_EQ(target.read().epoch, before.epoch);
    expect_root_orientation(target.read(), peuler({0, acos(-1.0) / 4, 0}));
    expect_root_orientation(target.read(), {0, 0, 0, 1}, false);
    AnimationChannelView channels[] = {source.channels[0], source.channels[0]};
    EXPECT_EQ(animation_mixer_action(source.mixer, {3, 1, channels, 2, false}), nullptr);
    EXPECT_EQ(animation_mixer_action(source.mixer, {3, 1, channels, 1, true}), nullptr);
    channels[0].root_motion = false;
    EXPECT_EQ(animation_mixer_action(source.mixer, {3, 1, channels, 1, false}), nullptr);
    EXPECT_FALSE(animation_mixer_update(source.mixer, 300));
    EXPECT_DOUBLE_EQ(animation_mixer_time(source.mixer), .5);
    EXPECT_DOUBLE_EQ(original->time, .5);
    EXPECT_EQ(source.read().sequence, before.sequence);
    expect_root_orientation(source.read(), peuler({0, acos(-1.0) / 4, 0}));
    EXPECT_EQ(source.binding.writes, 0u);
    ASSERT_TRUE(animation_mixer_update(target.mixer, .5));
    expect_root_orientation(target.read(), peuler({0, acos(-1.0) / 2, 0}));
    expect_root_orientation(before, peuler({0, acos(-1.0) / 4, 0}));
}

TEST(AnimationCore, RootRotationAndTranslationShareOneClipWithoutSharingTheirAccumulators) {
    AnimationRotationRootOwner owner;
    auto* unused = owner.turn();
    ASSERT_NE(unused, nullptr);
    owner.binding.values[1] = {{0, 0, 0}, {}, 3, ANIMATION_VECTOR};
    const double values[] = {0, 0, 0, 1, 0, 0, 2, 0, 0};
    AnimationChannelView channels[] = {
        owner.channels[0],
        {{owner.times, values, nullptr, nullptr, nullptr, 3, 3, ANIMATION_VECTOR, ANIMATION_LINEAR}, 1, nullptr, true}};
    auto* combined = animation_mixer_action(owner.mixer, {2, 1, channels, 2, false});
    ASSERT_NE(combined, nullptr);
    ASSERT_TRUE(animation_action_play(combined));
    ASSERT_TRUE(animation_mixer_update(owner.mixer, 1.5));
    expect_root_orientation(owner.read(), peuler({0, 3 * acos(-1.0) / 4, 0}));
    AnimationRootMotion translation = {};
    ASSERT_TRUE(animation_mixer_root_motion(owner.mixer, 1, &translation));
    EXPECT_EQ(translation.count, 3u);
    EXPECT_EQ(translation.type, ANIMATION_VECTOR);
    EXPECT_DOUBLE_EQ(translation.total[0], 3);
    EXPECT_EQ(owner.binding.writes, 0u);
}

TEST(AnimationCore, QuaternionCompositionSupportsAliasingAndRetainsInvalidDestinations) {
    double a[] = {0, 0, sqrt(.5), sqrt(.5)}, b[] = {0, sqrt(.5), 0, sqrt(.5)};
    ASSERT_TRUE(animation_quaternion_multiply(a, b, a));
    double matrix[16];
    ASSERT_TRUE(animation_quaternion_matrix(a, matrix));
    PhysicsVec expected = prot(pqmul(peuler({0, 0, acos(-1.0) / 2}), peuler({0, acos(-1.0) / 2, 0})), {1, 0, 0});
    EXPECT_NEAR(matrix[0], expected.x, 1e-12);
    EXPECT_NEAR(matrix[4], expected.y, 1e-12);
    EXPECT_NEAR(matrix[8], expected.z, 1e-12);
    const double invalid[4] = {};
    double retained[4];
    memcpy(retained, a, sizeof(a));
    EXPECT_FALSE(animation_quaternion_multiply(a, invalid, a));
    EXPECT_EQ(memcmp(a, retained, sizeof(a)), 0);
}

TEST(AnimationCore, TrackMappingRetainsTypedPosesEnvelopesMasksAndMarkerSequenceWithoutBorrowingTheMap) {
    AnimationTimelineTestOwner source, target;
    const AnimationValue original[] = {{{5}, {}, 1, ANIMATION_NUMBER}, {{0, 0, 0, 1}, {}, 4, ANIMATION_QUATERNION}};
    const AnimationValue reversed[] = {original[1], original[0]};
    ASSERT_TRUE(source.start(original));
    ASSERT_TRUE(target.start(reversed));
    const double times[] = {0, 1}, numbers[] = {0, 20}, quaternions[] = {0, 0, 0, 1, 0, sqrt(.5), 0, sqrt(.5)};
    AnimationChannelView channels[] = {
        {{times, numbers, nullptr, nullptr, nullptr, 2, 1, ANIMATION_NUMBER, ANIMATION_LINEAR}, 0},
        {{times, quaternions, nullptr, nullptr, nullptr, 2, 4, ANIMATION_QUATERNION, ANIMATION_LINEAR}, 1}};
    AnimationChannelView reordered[] = {channels[1], channels[0]};
    reordered[0].property = 0;
    reordered[1].property = 1;
    AnimationMarkerView markers[] = {{"first", .25, 0}, {"second", .5, 0}};
    auto* a = animation_mixer_action(source.binding.mixer, {1, 1, channels, 2, false, markers, 2});
    auto* b = animation_mixer_action(target.binding.mixer, {1, 1, reordered, 2, false, markers, 2});
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    AnimationChannelBlend masks[] = {{.25, nullptr}, {.5, nullptr}};
    ASSERT_TRUE(animation_action_set_blend(a, masks, 2));
    a->weight = .5;
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_mixer_update(source.binding.mixer, .4));
    EXPECT_NEAR(source.binding.values[0].numbers[0], 5.375, 1e-12);
    ASSERT_TRUE(animation_action_fade(a, 1, false));
    ASSERT_TRUE(animation_action_warp(a, .6, 1.2, 1));
    a->paused = true;
    unsigned map[] = {1, 0};
    AnimationActionPair pair = {b, a, map, 2};
    ASSERT_TRUE(animation_mixer_inherit(target.binding.mixer, source.binding.mixer, &pair, 1));
    EXPECT_EQ(b->identity, a->identity);
    EXPECT_DOUBLE_EQ(b->time, a->time);
    EXPECT_TRUE(b->paused);
    EXPECT_TRUE(b->fade.active);
    EXPECT_TRUE(b->warp.active);
    EXPECT_DOUBLE_EQ(b->fade.begin, a->fade.begin);
    EXPECT_DOUBLE_EQ(b->warp.end, a->warp.end);
    EXPECT_NEAR(target.binding.values[1].numbers[0], source.binding.values[0].numbers[0], 1e-12);
    map[0] = map[1] = 999;
    a->paused = b->paused = false;
    ASSERT_TRUE(animation_mixer_update(source.binding.mixer, .25));
    AnimationValue expected[] = {source.binding.values[0], source.binding.values[1]};
    animation_mixer_destroy(source.binding.mixer);
    source.binding.mixer = nullptr;
    ASSERT_TRUE(animation_mixer_update(target.binding.mixer, .25));
    EXPECT_NEAR(target.binding.values[1].numbers[0], expected[0].numbers[0], 1e-12);
    for (unsigned c = 0; c < 4; c++) {
        EXPECT_NEAR(target.binding.values[0].numbers[c], expected[1].numbers[c], 1e-12);
    }
    ASSERT_EQ(target.binding.delivered_count, 1u);
    EXPECT_STREQ(target.binding.delivered[0].marker, "second");
    EXPECT_EQ(target.binding.delivered[0].sequence, 2u);
}

TEST(AnimationCore, TrackMappingMatchesAuthoredReferencesBeforeRetainingOrReplacingNativeOverrides) {
    AnimationTimelineTestOwner source, target;
    const AnimationValue original[] = {{{5}, {}, 1, ANIMATION_NUMBER}, {{0, 0, 0, 1}, {}, 4, ANIMATION_QUATERNION}};
    const AnimationValue reversed[] = {original[1], original[0]};
    ASSERT_TRUE(source.start(original));
    ASSERT_TRUE(target.start(reversed));
    const double times[] = {0, 1}, numbers[] = {12, 18};
    const double rotations[] = {0, sqrt(.5), 0, sqrt(.5), 0, sqrt(.5), 0, sqrt(.5)};
    double number_reference = 2, new_reference = 6, native_reference = 4;
    double rotation_reference[] = {0, 0, sin(.2), cos(.2)}, native_rotation[] = {sin(.1), 0, 0, cos(.1)};
    AnimationChannelBlend declared[] = {{1, &number_reference}, {1, rotation_reference}};
    AnimationChannelBlend edited = {.75, &new_reference};
    AnimationChannelView channels[] = {
        {{times, numbers, nullptr, nullptr, nullptr, 2, 1, ANIMATION_NUMBER, ANIMATION_LINEAR}, 0, declared},
        {{times, rotations, nullptr, nullptr, nullptr, 2, 4, ANIMATION_QUATERNION, ANIMATION_LINEAR}, 1, declared + 1}};
    AnimationChannelView reordered[] = {channels[1], channels[0]};
    reordered[0].property = 0;
    reordered[1].property = 1;
    reordered[1].blend = &edited;
    auto* a = animation_mixer_action(source.binding.mixer, {1, 1, channels, 2, true});
    auto* b = animation_mixer_action(target.binding.mixer, {1, 1, reordered, 2, true});
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    AnimationChannelBlend overrides[] = {{.3, &native_reference}, {.5, native_rotation}};
    ASSERT_TRUE(animation_action_set_blend(a, overrides, 2));
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_mixer_update(source.binding.mixer, .5));
    unsigned map[] = {1, 0};
    AnimationActionPair pair = {b, a, map, 2};
    ASSERT_TRUE(animation_mixer_inherit(target.binding.mixer, source.binding.mixer, &pair, 1));
    EXPECT_NEAR(source.binding.values[0].numbers[0], 8.3, 1e-12);
    EXPECT_NEAR(target.binding.values[1].numbers[0], 11.75, 1e-12);
    for (unsigned c = 0; c < 4; c++) {
        EXPECT_NEAR(target.binding.values[0].numbers[c], source.binding.values[1].numbers[c], 1e-12);
    }
    EXPECT_DOUBLE_EQ(b->time, .5);
    AnimationValue expected = source.binding.values[1];
    animation_mixer_destroy(source.binding.mixer);
    source.binding.mixer = nullptr;
    ASSERT_TRUE(animation_mixer_update(target.binding.mixer, .25));
    EXPECT_NEAR(target.binding.values[1].numbers[0], 12.875, 1e-12);
    for (unsigned c = 0; c < 4; c++) {
        EXPECT_NEAR(target.binding.values[0].numbers[c], expected.numbers[c], 1e-12);
    }
}

TEST(AnimationCore, TrackMappingTransfersTranslationAndQuaternionRootTotalsAcrossBindingAndChannelOrder) {
    AnimationTimelineTestOwner source, target;
    const AnimationValue original[] = {{{0}, {}, 3, ANIMATION_VECTOR}, {{0, 0, 0, 1}, {}, 4, ANIMATION_QUATERNION}};
    const AnimationValue reversed[] = {original[1], original[0]};
    ASSERT_TRUE(source.start(original));
    ASSERT_TRUE(target.start(reversed));
    const double times[] = {0, 1}, positions[] = {0, 0, 0, 2, 0, 0};
    const double rotations[] = {0, 0, 0, 1, 0, sqrt(.5), 0, sqrt(.5)};
    AnimationChannelView channels[] = {
        {{times, positions, nullptr, nullptr, nullptr, 2, 3, ANIMATION_VECTOR, ANIMATION_LINEAR}, 0, nullptr, true},
        {{times, rotations, nullptr, nullptr, nullptr, 2, 4, ANIMATION_QUATERNION, ANIMATION_LINEAR},
         1,
         nullptr,
         true}};
    AnimationChannelView reordered[] = {channels[1], channels[0]};
    reordered[0].property = 0;
    reordered[1].property = 1;
    auto* a = animation_mixer_action(source.binding.mixer, {1, 1, channels, 2, false});
    auto* b = animation_mixer_action(target.binding.mixer, {1, 1, reordered, 2, false});
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    AnimationChannelBlend masks[] = {{.5, nullptr}, {.75, nullptr}};
    ASSERT_TRUE(animation_action_set_blend(a, masks, 2));
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_mixer_update(source.binding.mixer, .5));
    unsigned map[] = {1, 0};
    AnimationActionPair pair = {b, a, map, 2};
    ASSERT_TRUE(animation_mixer_inherit(target.binding.mixer, source.binding.mixer, &pair, 1));
    for (unsigned pass = 0; pass < 2; pass++) {
        for (unsigned property = 0; property < 2; property++) {
            AnimationRootMotion before = {}, after = {};
            ASSERT_TRUE(animation_mixer_root_motion(source.binding.mixer, property, &before));
            ASSERT_TRUE(animation_mixer_root_motion(target.binding.mixer, 1 - property, &after));
            EXPECT_EQ(after.epoch, before.epoch);
            EXPECT_EQ(after.type, before.type);
            for (unsigned c = 0; c < before.count; c++) {
                EXPECT_NEAR(after.total[c], before.total[c], 1e-12);
            }
        }
        if (!pass) {
            ASSERT_TRUE(animation_mixer_update(source.binding.mixer, .25));
            ASSERT_TRUE(animation_mixer_update(target.binding.mixer, .25));
        }
    }
}

TEST(AnimationCore, TrackMappingRejectsInvalidSpansPermutationsAndRolesBeforeChangingPlaybackOrBindings) {
    AnimationTimelineTestOwner source, target;
    const AnimationValue original[] = {{{5}, {}, 1, ANIMATION_NUMBER}, {{0, 0, 0, 1}, {}, 4, ANIMATION_QUATERNION}};
    ASSERT_TRUE(source.start(original));
    ASSERT_TRUE(target.start(original));
    const double times[] = {0, 1}, numbers[] = {0, 20}, rotations[] = {0, 0, 0, 1, 0, sqrt(.5), 0, sqrt(.5)};
    AnimationChannelView channels[] = {
        {{times, numbers, nullptr, nullptr, nullptr, 2, 1, ANIMATION_NUMBER, ANIMATION_LINEAR}, 0},
        {{times, rotations, nullptr, nullptr, nullptr, 2, 4, ANIMATION_QUATERNION, ANIMATION_LINEAR}, 1}};
    auto* a = animation_mixer_action(source.binding.mixer, {1, 1, channels, 2, false});
    auto* b = animation_mixer_action(target.binding.mixer, {1, 1, channels, 2, false});
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_TRUE(animation_action_play(a));
    ASSERT_TRUE(animation_action_play(b));
    ASSERT_TRUE(animation_mixer_update(source.binding.mixer, .25));
    ASSERT_TRUE(animation_mixer_update(target.binding.mixer, .1));
    unsigned short_map[] = {0}, identity[] = {0, 1}, duplicate[] = {0, 0}, outside[] = {0, 2}, types[] = {1, 0};
    AnimationActionPair cases[] = {{b, a, short_map, 1}, {b, a, duplicate, 2},
                                   {b, a, outside, 2},   {b, a, types, 2},
                                   {b, a, nullptr, 2},   {b, a, identity, ANIMATION_CHANNEL_LIMIT + 1}};
    unsigned writes = target.binding.writes;
    for (const auto& pair : cases) {
        EXPECT_FALSE(animation_mixer_inherit(target.binding.mixer, source.binding.mixer, &pair, 1));
        EXPECT_DOUBLE_EQ(animation_mixer_time(target.binding.mixer), .1);
        EXPECT_DOUBLE_EQ(b->time, .1);
        EXPECT_EQ(target.binding.writes, writes);
    }
    EXPECT_DOUBLE_EQ(a->time, .25);
    AnimationRootTestOwner root, pose;
    auto* r = root.create();
    auto* p = pose.create(1, nullptr, false);
    ASSERT_NE(r, nullptr);
    ASSERT_NE(p, nullptr);
    AnimationActionPair roles = {p, r, short_map, 1};
    EXPECT_FALSE(animation_mixer_inherit(pose.mixer, root.mixer, &roles, 1));
    EXPECT_DOUBLE_EQ(animation_mixer_time(pose.mixer), 0);
}

TEST(Scene3dRotation, MatrixConversionPreservesHalfTurnsAndComposedRotations) {
    for(unsigned sample=0;sample<96;sample++) {
        PhysicsVec angles=sample<3?pmul(pbase(sample),acos(-1.0)):pv(.17*sample,-.31*sample,.53*sample);
        PhysicsQuat expected=peuler(angles);double rotation[9],q[4]={};
        for(unsigned column=0;column<3;column++){PhysicsVec axis=prot(expected,pbase(column));for(unsigned row=0;row<3;row++)rotation[row*3+column]=paxis(axis,row);}
        ASSERT_TRUE(math_rotation_quaternion(rotation,q));PhysicsQuat actual={q[0],q[1],q[2],q[3]};
        EXPECT_NEAR(fabs(actual.x*expected.x+actual.y*expected.y+actual.z*expected.z+actual.w*expected.w),1,1e-12);
        EXPECT_LT(plen(psub(prot(actual,{1,2,3}),prot(expected,{1,2,3}))),1e-11);
    }
    double invalid[9]={NAN},retained[4]={1,2,3,4};EXPECT_FALSE(math_rotation_quaternion(invalid,retained));
    EXPECT_DOUBLE_EQ(retained[0],1);EXPECT_DOUBLE_EQ(retained[3],4);
}

struct Scene3dNavigationOwner {
    Scene3dRuntime* runtime=nullptr;Scene3dNavigation* cache=nullptr;
    ~Scene3dNavigationOwner(){scene3d_navigation_destroy(cache);scene3d_runtime_destroy(runtime);}
    bool create(DomElement* root) {
        runtime=scene3d_runtime_create(root);if(!runtime)return false;
        cache=scene3d_navigation_create(root,runtime);return cache!=nullptr;
    }
};

TEST(Scene3dPlatform, NativeHostCleanupRetainsTheApplicationRuntime) {
    for (unsigned cycle = 0; cycle < 8; cycle++) {
        SCOPED_TRACE(cycle);
        UiContext host{};
        ASSERT_EQ(ui_context_init(&host, true, 1), 0);
        ASSERT_TRUE(ui_context_enable_native_graphics(&host));
        double ready_time = radiant_platform_time();
        ui_context_cleanup(&host);
        // a document host releases its window, not the application's Cocoa delegate or clock.
        int monitor_count = 0;
        EXPECT_NE(glfwGetMonitors(&monitor_count), nullptr);
        EXPECT_GT(monitor_count, 0);
        EXPECT_GE(radiant_platform_time(), ready_time);
    }
}

class Scene3dTest : public ::testing::Test {
protected:
    UiContext ui{};
    DomDocument doc{};
    DomElement* root=nullptr;
    DomElement* camera=nullptr;
    DomDocument* page=nullptr;
    Pool *typed_input_pool = nullptr; // typed input survives until after document teardown
    void SetUp() override {
        // rendered tests explicitly opt into native graphics; absence is a failure.
        setenv("LAMBDA_HEADLESS_GLFW_WINDOW","1",1);
        ASSERT_TRUE(radiant_register_dom_engine_providers());
        ASSERT_EQ(ui_context_init(&ui,true,1),0);
        typed_input_pool = pool_create();
        ASSERT_NE(typed_input_pool, nullptr);
        Input *source_input = Input::create(typed_input_pool);
        ASSERT_NE(source_input, nullptr);
        // typed DOM copies require an initialized Input as well as their source arena.
        ASSERT_TRUE(doc.init(source_input));
        doc.url=lam::own(get_current_dir());ASSERT_NE(doc.url,nullptr);
        ui.document=lam::up(&doc);doc.js.host_ui_context=&ui;
        create_scene_root();
        ASSERT_NE(root, nullptr);
        ASSERT_NE(camera, nullptr);
        doc.root = lam::up(root);
    }
    void TearDown() override {
        ui.document = nullptr;
        if (page)
            free_document(page);
        url_destroy(doc.url);
        doc.url = nullptr;
        doc.destroy();
        pool_destroy(typed_input_pool);
        ui_context_cleanup(&ui);
        unsetenv("LAMBDA_HEADLESS_GLFW_WINDOW");
    }
    void create_scene_root() {
        root = element("scene");
        ASSERT_NE(root, nullptr);
        camera = element("camera", root);
        ASSERT_NE(camera, nullptr);
        attr(camera, "type", "perspective");
        attr(camera, "id", "main");
        attr(camera, "position", "0 0 4");
        attr(camera, "target", "0 0 0");
        attr(camera, "fov", "90");
        attr(root, "camera", "main");
    }
    DomElement* element(const char* tag, DomElement* parent=nullptr) {
        DomElement* result=DomElement::create(&doc,tag,nullptr);
        if (result && parent) EXPECT_TRUE(parent->append_child(result));
        return result;
    }
    DomElement* typed_track(MarkBuilder& builder,DomElement* clip,const char* path,Item times,Item values) {
        Item source=builder.element("keyframe-track").attr("path",builder.createStringItem(path))
            .attr("type",builder.createSymbolItem("vector")).attr("times",times).attr("values",values).final();
        DomElement* track=build_dom_tree_from_element(source.element,&doc,clip);
        if(track) mutated(clip);return track;
    }
    // publish a test edit as the DOM does: the document epoch and the layer generation of the node and
    // every ancestor advance, and scene caches compare both
    void mutated(DomNode* node=nullptr) { dom_notify_mutation(DOM_JS_MUTATION_UNKNOWN,node?node:root,nullptr); }
    void attr(DomElement* node,const char* name,const char* value) {
        ASSERT_TRUE(node->set_attribute(name,value));mutated(node);
    }
    DomElement* layer_track(const char* id, const char* path, const char* values, bool additive = false,
                            const char* weight = "1", const char* reference = nullptr) {
        auto* clip = element("animation-clip", root);
        attr(clip, "id", id);
        attr(clip, "additive", additive ? "true" : "false");
        auto* track = element("keyframe-track", clip);
        attr(track, "path", path);
        attr(track, "times", "0 1");
        attr(track, "values", values);
        attr(track, "weight", weight);
        if (reference) {
            attr(track, "reference", reference);
        }
        return track;
    }
    DomElement* wide_morph_target() {
        auto* target = element("mesh", root);
        attr(target, "id", "face");
        StrBuf* defaults = strbuf_new();
        StrBuf* values = strbuf_new();
        for (unsigned i = 0; i < 57; i++) {
            strbuf_append_format(defaults, "%s0", i ? " " : "");
            strbuf_append_format(values, "%s0", i ? " " : "");
        }
        for (unsigned i = 0; i < 57; i++) strbuf_append_format(values, " %u", i);
        attr(target, "morph-weights", defaults->str);
        layer_track("wide", "face.morph-weights", values->str);
        strbuf_free(defaults); strbuf_free(values);
        return target;
    }
    void wide_render_weights(DomElement* object, bool active) {
        StrBuf* weights = strbuf_new();
        for (unsigned t = 0; t < 57; t++)
            strbuf_append_format(weights, "%s%d", t ? " " : "", active && t == 56 ? 1 : 0);
        attr(object, "morph-weights", weights->str); strbuf_free(weights);
    }
    void wide_render_morph(DomElement* geometry, DomElement* object, bool active) {
        StrBuf* deltas = strbuf_new();
        for (unsigned t = 0; t < 57; t++) {
            for (unsigned v = 0; v < 3; v++)
                strbuf_append_format(deltas, "%s%d 0 0", deltas->length ? " " : "", t == 56 ? 1 : 0);
        }
        attr(geometry, "morph-positions", deltas->str); strbuf_free(deltas);
        wide_render_weights(object, active);
    }
    struct RootMotionStage {
        DomElement *body, *hips, *track, *wall, *config;
    };
    RootMotionStage root_motion_stage(bool obstacle = true) {
        auto* config = element("physics", root);
        attr(config, "gravity", "0 0 0");
        attr(config, "state", "paused");
        attr(config, "timestep", ".01");
        auto* body = element("rigid-body", root);
        attr(body, "id", "walker");
        attr(body, "type", "kinematic-position");
        attr(body, "root-motion-source", "hips");
        auto* capsule = element("collider", body);
        attr(capsule, "id", "capsule");
        attr(capsule, "shape", "capsule");
        attr(capsule, "radius", ".25");
        attr(capsule, "height", "1");
        auto* hips = element("group", body);
        attr(hips, "id", "hips");
        auto* track = layer_track("walk", "hips.position", "0 0 0 2 0 0");
        attr(track, "root-motion", "true");
        attr(track->parent->as_element(), "autoplay", "true");
        DomElement* wall = nullptr;
        if (obstacle) {
            wall = element("rigid-body", root);
            attr(wall, "id", "wall");
            attr(wall, "type", "fixed");
            attr(wall, "position", "1 0 0");
            auto* shape = element("collider", wall);
            attr(shape, "id", "wall-shape");
            attr(shape, "shape", "box");
            attr(shape, "size", ".1 4 4");
        }
        return {body, hips, track, wall, config};
    }
    DomElement* root_turn(const RootMotionStage& stage,
                          const char* values = "0 0 0 1 0 .7071067811865475 0 .7071067811865476") {
        auto* track = element("keyframe-track", stage.track->parent->as_element());
        attr(track, "path", "hips.quaternion");
        attr(track, "times", "0 1");
        attr(track, "values", values);
        attr(track, "root-motion", "true");
        return track;
    }
    DomElement* navigation_asset(const char* id="routes",const char* data="{\"type\":\"grid\",\"size\":[3,3]}",DomElement* resources=nullptr,const char* tag="navigation-grid") {
        if(!resources)resources=element("resources",root);
        auto* asset=element(tag,resources);attr(asset,"id",id);attr(asset,"data",data);return asset;
    }
    bool wait_navigation_bake() {
        uint64_t deadline=time_now_us()+5000000;
        do {
            if(item_is_error(run_js("jobRequest('poll',jobToken)")))return false;pump_js();
            if(ItemReader(run_js("jobState.finished===true").to_const()).asBool())return true;
        }while(time_now_us()<deadline);
        return false;
    }
    bool start_navigation_bake(bool publish=true) {
        if(item_is_error(run_js("jobRequest('start')")))return false;pump_js();
        if(item_is_error(run_js("globalThis.jobToken=jobState.token"))||!wait_navigation_bake())return false;
        if(publish){if(item_is_error(run_js("jobRequest('publish',jobToken)")))return false;pump_js();}return true;
    }
    Item agent_command(const char* json, DomElement* target = nullptr) {
        struct Source {Pool* pool=pool_create();~Source(){pool_destroy(pool);}} source;
        Input* input=Input::create(source.pool);bool valid=false;Item request=parse_json_to_item_strict(input,json,&valid);
        EXPECT_TRUE(valid);
        return valid ? scene3d_control(target ? target : root, request) : ItemError;
    }
    void agent_pair_positions(NavigationVec* points) {
        const char* requests[] = {R"({"operation":"navigation_agent_read","agent":"a0"})",
                                  R"({"operation":"navigation_agent_read","agent":"a1"})"};
        for (unsigned i = 0; i < 2; i++) {
            Item value = agent_command(requests[i]);
            ASSERT_FALSE(item_is_error(value));
            auto position = ItemReader(value.to_const()).asMap().get("position").asArray();
            points[i] = {position.get(0).asFloat(), position.get(1).asFloat(), position.get(2).asFloat()};
        }
    }
    Item attach_agent(const char* id="a0",const char* body="walker0",const char* options="{}") {
        char request[1024];snprintf(request,sizeof(request),R"({"operation":"navigation_agent_attach","agent":"%s","asset":"walkable","movement":{"body":"%s","skin":0.01},"options":%s})",id,body,options);
        return agent_command(request);
    }
    DomElement* agent_stage(unsigned count=1,DomElement** settings=nullptr,DomElement** floor_node=nullptr,DomElement** walker=nullptr) {
        auto* config=element("physics",root);attr(config,"state","paused");attr(config,"timestep",".1");attr(config,"gravity","0 0 0");
        if(settings)*settings=config;
        auto* ground=element("rigid-body",root);attr(ground,"id","floor");attr(ground,"type","fixed");attr(ground,"position","4 -.5 4");
        if(floor_node)*floor_node=ground;
        auto* box=element("collider",ground);attr(box,"id","floor-box");attr(box,"shape","box");attr(box,"size","20 1 20");
        for(unsigned i=0;i<count;i++) {
            char id[32],position[64];snprintf(id,sizeof(id),"walker%u",i);snprintf(position,sizeof(position),"1.5 .51 %g",1.5+.5*i);
            auto* body=element("rigid-body",root);attr(body,"id",id);attr(body,"type","kinematic-position");attr(body,"position",position);
            if(walker&&i==0)*walker=body;
            auto* capsule=element("collider",body);snprintf(id,sizeof(id),"capsule%u",i);attr(capsule,"id",id);attr(capsule,"shape","capsule");attr(capsule,"radius",".2");attr(capsule,"height",".6");
        }
        return navigation_asset("walkable",R"({"type":"bake","settings":{"low":[0,-1,0],"high":[8,4,8],"cell_size":0.5,"cell_height":0.125,"radius":0.25,"height":1.25,"max_step":0.25,"representation":"polygons"},"triangles":[[[0,0,0],[0,0,8],[8,0,8]],[[0,0,0],[8,0,8],[8,0,0]]]})",nullptr,"navigation-bake");
    }
    void agent_terrain(const char* vertices,const char* indices,const char* bake,const char* start) {
        DomElement *floor_node=nullptr,*walker=nullptr;auto* asset=agent_stage(1,nullptr,&floor_node,&walker);
        attr(asset,"data",bake);attr(floor_node,"position","0 0 0");attr(walker,"position",start);
        auto* collider=floor_node->first_child->as_element();attr(collider,"shape","mesh");
        attr(collider,"vertices",vertices);attr(collider,"indices",indices);
    }
    DomElement* mesh(const char* geometry="plane",const char* color="#ff0000",const char* material="basic",DomElement* parent=nullptr,const char* tag="mesh") {
        DomElement* result=element(tag,parent?parent:root);
        DomElement* g=element("geometry",result);attr(g,"type",geometry);attr(g,"size","2 2 2");
        DomElement* m=element("material",result);attr(m,"type",material);attr(m,"color",color);
        return result;
    }
    enum ParticleHistoryProfile { PARTICLE_HISTORY_ANALYTIC, PARTICLE_HISTORY_NOISE, PARTICLE_HISTORY_VELOCITY };
    DomElement *particle_emitter(const char *id = "sparks", const char *shape = "point", DomElement *parent = nullptr) {
        auto *emitter = mesh("plane", "#ff0000", "basic", parent, "particle-emitter");
        attr(emitter, "id", id);
        attr(emitter, "backend", "cpu");
        attr(emitter, "shape", shape);
        attr(emitter, "capacity", "8");
        attr(emitter, "burst", "1");
        attr(emitter, "rate", "0");
        attr(emitter, "seed", "18446744073709551615");
        attr(emitter, "gravity", "0 0 0");
        attr(emitter, "lifetime", "2");
        attr(emitter, "size", ".25");
        return emitter;
    }
    void check_particle_spawn_bridge(bool gpu);
    void check_particle_spawn_rotation(bool gpu);
    void check_particle_spawn_maximum(bool gpu);
    struct ParticleSpawnTestRequest {
        DomElement *emitter;
        unsigned count, depth;
        Scene3dVec position, velocity;
        bool positioned;
        Scene3dVec rotation;
        bool rotated;
    };
    Item particle_spawn_batch(const ParticleSpawnTestRequest *values, unsigned count, uint64_t sequence = 0,
                              uint64_t tick = 0, const Scene3dRuntimeStats *envelope = nullptr) {
        if (!scene3d_prepare_animations(root)) return ItemError;
        Scene3dRuntimeStats current; if (!scene3d_runtime_stats(scene3d_runtime(root), &current)) return ItemError;
        const auto &clock = envelope ? *envelope : current;
        RootedValueBuilder batch(RootedValueBuilder::DATA_MAP), request(RootedValueBuilder::DATA_MAP), commands(true);
        batch.put("session", box_uint64_value(clock.session)); batch.put("generation", box_uint64_value(clock.generation));
        batch.put("service_generation", box_uint64_value(clock.service_generations[SCENE3D_TICK_PARTICLES]));
        batch.put("sequence", box_uint64_value(sequence ? sequence : current.command_sequence + 1));
        batch.put("tick", box_uint64_value(tick ? tick : current.ticks + 1));
        for (unsigned i = 0; i < count; i++) {
            Scene3dEmitterView view;
            if (!scene3d_particles_view(scene3d_particles(root), values[i].emitter, &view)) return ItemError;
            RootedValueBuilder command(RootedValueBuilder::DATA_MAP);
            command.put("op", Item{.item=s2it(heap_create_name("spawn"))});
            command.put("emitter", Item{.item=s2it(heap_create_name(scene3d_text(values[i].emitter,"id")))});
            command.put("identity", box_uint64_value(view.identity));
            command.put("count", Item{.item=i2it(values[i].count)}); command.put("depth", Item{.item=i2it(values[i].depth)});
            if (values[i].positioned) command.put("position", navigation_point_value({values[i].position.x,values[i].position.y,values[i].position.z},3));
            command.put("velocity", navigation_point_value({values[i].velocity.x,values[i].velocity.y,values[i].velocity.z},3));
            if (values[i].rotated) command.put("rotation", navigation_point_value({values[i].rotation.x,values[i].rotation.y,values[i].rotation.z},3));
            commands.append(command.value.get());
        }
        batch.put("commands", commands.value.get()); request.put("batch",batch.value.get());
        request.put("operation", Item{.item=s2it(heap_create_name("particle_commands"))});
        return scene3d_control(root,request.value.get());
    }
    void check_particle_spawn_space(bool gpu, bool world) {
        particle_clock(); auto *parent = element("group",root);
        attr(parent,"position","10 20 0"); attr(parent,"scale","2 1 1"); attr(parent,"rotation","0 0 1.5707963267948966");
        auto *emitter=particle_emitter("children","point",parent); attr(emitter,"backend",gpu?"gpu":"cpu");
        attr(emitter,"space",world?"world":"local"); attr(emitter,"emitting","false"); attr(emitter,"velocity","1 0 0");
        ParticleSpawnTestRequest requests[]={{emitter,2,3,{3,4,0},{3,0,0},true}};
        ASSERT_FALSE(item_is_error(particle_spawn_batch(requests,1))); auto *runtime=scene3d_runtime(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime,1)); Scene3dParticleSample sample;
        auto *owner=scene3d_particles(root); ASSERT_TRUE(scene3d_particles_sample(owner,emitter,0,&sample));
        EXPECT_NEAR(sample.position.x,3,3e-6); EXPECT_NEAR(sample.position.y,4,3e-6); EXPECT_EQ(sample.depth,3u);
        EXPECT_NEAR(sample.velocity.x,world?3:4,3e-6); EXPECT_NEAR(sample.velocity.y,world?2:0,3e-6);
        attr(parent,"position","100 200 0"); ASSERT_NE(scene3d_prepare_animations(root),nullptr);
        ASSERT_TRUE(scene3d_runtime_step(runtime,1)); scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner,emitter,0,&sample));
        EXPECT_NEAR(sample.position.x,world?3.3:3.4,3e-6); EXPECT_NEAR(sample.position.y,world?4.2:4,3e-6);
    }
    DomElement *particle_curve(DomElement *emitter, const char *tag, const char *times, const char *values) {
        auto *curve = element(tag, emitter);
        attr(curve, "times", times);
        attr(curve, "values", values);
        return curve;
    }
    void check_particle_trail_bridge(bool gpu);
    void check_particle_trail_checkpoint(bool stateful);
    void check_particle_trail_admits_bounded_history_without_changing_heads(bool gpu);
    void check_particle_trail_renders_history_and_clips_its_time_window(bool gpu);
    void check_particle_trail_edits_retain_heads_and_reset_only_changed_sample_counts(bool gpu);
    void check_particle_trail_rejected_peer_cannot_publish_candidate_history(bool gpu);
    void check_particle_trail_drops_recycle_and_expiry_respect_physical_ownership(bool gpu);
    void check_particle_trail_samples_curved_gravity_motion_and_variable_steps(bool gpu);
    void check_particle_trail_padded_and_maximum_storage_reject_scene_point_overflow(bool gpu);
    void check_particle_trail_fade_uses_sample_ages_and_keeps_the_head_color(bool gpu);
    void check_particle_trail_atlas_and_color_curves_use_committed_head_style(bool gpu);
    void check_particle_trail_retains_historical_centers_outside_the_head_frustum(bool gpu);
    void check_particle_trail_maximum_live_storage_renders_and_recovers_last_physical_slot(bool gpu);
    void check_particle_trail_second_texture_row_uses_physical_slots_and_transparent_order(bool gpu);
    DomElement *particle_trail(DomElement *emitter, const char *segments = "8", const char *width = ".25") {
        auto *trail = element("particle-trail", emitter);
        attr(trail, "segments", segments); attr(trail, "width", width); attr(trail, "fade", "false");
        return trail;
    }
    void check_particle_trail_space(bool world, bool gpu = false) {
        particle_clock(); attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
        auto *parent = element("group", root); attr(parent, "position", "-.5 0 0"); attr(parent, "scale", "2 1 1");
        auto *emitter = particle_emitter("trail", "point", parent); attr(emitter, "space", world ? "world" : "local");
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "velocity", "1 0 0"); particle_curve(emitter, "particle-size-curve", "0 1", "0 0");
        auto *trail = particle_trail(emitter, "8", ".125"); attr(trail, "lifetime", "1");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 6));
        auto *image = snapshot(); ASSERT_NE(image, nullptr);
        pixel(image, 64, 64, 255, 0, 0); EXPECT_EQ(color_span(image, 3, 64, true), world ? 4u : 8u);
        attr(parent, "position", ".5 0 0"); image = snapshot(); ASSERT_NE(image, nullptr);
        pixel(image, 64, 64, world ? 255 : 0, 0, 0, world ? 255 : 0);
        pixel(image, 96, 64, world ? 0 : 255, 0, 0, world ? 0 : 255);
        Scene3dParticleTrailPoint points[64]; unsigned count;
        ASSERT_TRUE(scene3d_particles_trail_samples(scene3d_particles(root), emitter, 0, points, &count));
        ASSERT_EQ(count, 6u); EXPECT_NEAR(points[0].position.x, .5, 1e-6);
        EXPECT_NEAR(points[5].position.x, world ? -.5 : 0, 1e-6);
    }
    DomElement *particle_rotation_curve(DomElement *emitter, const char *times = "0 .2 .8 1",
                                        const char *values = "0 0 0 2 -4 6 -4 2 -6 0 0 0") {
        return particle_curve(emitter, "particle-rotation-curve", times, values);
    }
    void check_particle_billboard_facing(bool gpu, bool perspective = false) {
        particle_clock();
        if (!perspective) { attr(camera, "type", "orthographic"); attr(camera, "view_height", "4"); }
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "presentation", "billboard"); attr(emitter, "size", "1");
        attr(emitter->first_child->as_element(), "size", "2 .5 1");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        auto *image = snapshot(); ASSERT_NE(image, nullptr);
        EXPECT_EQ(color_span(image, 3, 64), perspective ? 32u : 64u);
        EXPECT_EQ(color_span(image, 3, 64, true), perspective ? 8u : 16u);
        uint8_t original[128 * 128 * 4]; memcpy(original, image->pixels, sizeof(original));
        auto *owner = scene3d_particles(root); Scene3dEmitterView before, after;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        attr(camera, "position", "4 0 0"); image = snapshot(); ASSERT_NE(image, nullptr);
        EXPECT_EQ(memcmp(original, image->pixels, sizeof(original)), 0);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.time, before.time); EXPECT_EQ(after.sequence, before.sequence); EXPECT_EQ(after.gpu_readbacks, 0u);
        scene3d_context_lost(root); image = snapshot(); ASSERT_NE(image, nullptr);
        EXPECT_EQ(memcmp(original, image->pixels, sizeof(original)), 0);
    }
    DomElement *billboard_scaled_camera() {
        attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
        EXPECT_TRUE(camera->remove_attribute("target")); doc.advance_mutation_epoch();
        auto *parent = element("group", root); attr(parent, "scale", "2 1 1");
        EXPECT_TRUE(root->remove_child(camera)); EXPECT_TRUE(parent->append_child(camera)); doc.advance_mutation_epoch();
        return parent;
    }
    void check_particle_billboard_affine_camera(bool gpu) {
        auto *camera_parent = billboard_scaled_camera(); particle_clock();
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "presentation", "billboard"); attr(emitter, "size", "1");
        attr(emitter->first_child->as_element(), "size", "2 .5 1");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        auto *image = snapshot(); ASSERT_NE(image, nullptr);
        // camera parents contribute eye/up; the existing look-at view normalizes their scale.
        EXPECT_EQ(color_span(image, 3, 64), 64u); EXPECT_EQ(color_span(image, 3, 64, true), 16u);
        uint8_t original[128 * 128 * 4]; memcpy(original, image->pixels, sizeof(original));
        attr(camera_parent, "rotation", "0 0 1.5707963267948966");
        image = snapshot(); ASSERT_NE(image, nullptr); EXPECT_EQ(memcmp(original, image->pixels, sizeof(original)), 0);
    }
    void check_particle_billboard_roll_scale(bool gpu, bool world) {
        particle_clock(); attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
        auto *parent = element("group", root); attr(parent, "scale", "-2 1 1"); attr(parent, "rotation", "0 .4 1.2");
        auto *emitter = particle_emitter("rolled", "point", parent); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "space", world ? "world" : "local"); attr(emitter, "presentation", "billboard"); attr(emitter, "size", ".5");
        attr(emitter->first_child->as_element(), "size", "2 .5 1");
        particle_rotation_curve(emitter, "0 1", "1 .7 1.5707963267948966 1 .7 1.5707963267948966");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        auto *image = snapshot(); ASSERT_NE(image, nullptr);
        EXPECT_EQ(color_span(image, 3, 64), 8u); EXPECT_EQ(color_span(image, 3, 64, true), 64u);
        attr(parent, "scale", "4 3 2"); attr(parent, "rotation", ".3 1 .5");
        image = snapshot(); ASSERT_NE(image, nullptr);
        EXPECT_EQ(color_span(image, 3, 64), world ? 8u : 24u);
        EXPECT_EQ(color_span(image, 3, 64, true), world ? 64u : 128u);
        auto *owner = scene3d_particles(root); Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view)); EXPECT_EQ(view.gpu_readbacks, 0u);
        EXPECT_TRUE(view.billboard); EXPECT_NEAR(view.time, .1, 1e-12);
        Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.rotation.x, 1, 1e-6); EXPECT_NEAR(sample.rotation.y, .7, 1e-6);
        EXPECT_NEAR(sample.rotation.z, acos(-1.) * .5, 1e-6);
        scene3d_context_lost(root); image = snapshot(); ASSERT_NE(image, nullptr);
        EXPECT_EQ(color_span(image, 3, 64), world ? 8u : 24u);
    }
    void check_particle_billboard_frustum(bool gpu) {
        particle_clock(); attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "presentation", "billboard"); attr(emitter, "position", "2.4 0 0");
        attr(emitter, "scale", ".1 2 1"); attr(emitter, "size", "1");
        attr(emitter->first_child->as_element(), "size", "2 .5 1");
        particle_rotation_curve(emitter, "0 1", "0 0 1.5707963267948966 0 0 1.5707963267948966");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        auto *image = snapshot(); ASSERT_NE(image, nullptr); pixel(image, 126, 64, 255, 0, 0);
        uint8_t original[128 * 128 * 4]; memcpy(original, image->pixels, sizeof(original));
        attr(root, "frustum-culling", "false"); image = snapshot(); ASSERT_NE(image, nullptr);
        EXPECT_EQ(memcmp(original, image->pixels, sizeof(original)), 0);
    }
    void check_particle_billboard_switch(bool gpu) {
        particle_clock(); attr(camera, "position", "4 0 0");
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu"); attr(emitter, "size", "1");
        attr(emitter, "velocity", "1 0 0");
        attr(emitter->first_child->as_element(), "size", "2 .5 1");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
        pixel(snapshot(), 64, 64, 0, 0, 0, 0);
        auto *owner = scene3d_particles(root); Scene3dEmitterView before, after;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        attr(emitter, "presentation", "billboard"); pixel(snapshot(), 64, 64, 255, 0, 0);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_TRUE(after.billboard); EXPECT_EQ(after.time, before.time); EXPECT_EQ(after.sequence, before.sequence);
        EXPECT_EQ(after.gpu_readbacks, 0u);
        Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, .1, 1e-6); EXPECT_NEAR(sample.velocity.x, 1, 1e-6);
        attr(emitter, "presentation", "mesh"); pixel(snapshot(), 64, 64, 0, 0, 0, 0);
        attr(emitter, "presentation", "billboard"); ASSERT_NE(snapshot(), nullptr);
        ASSERT_TRUE(scene3d_seek(root, 3)); scene3d_context_lost(root); pixel(snapshot(), 64, 64, 255, 0, 0);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.age, .2, 1e-12); EXPECT_EQ(sample.sequence, 0u); EXPECT_NEAR(sample.position.x, .2, 1e-6);
    }
    void check_particle_billboard_last_row(bool gpu) {
        particle_clock(); attr(camera, "type", "orthographic"); attr(camera, "view_height", "4"); attr(camera, "position", "4 0 0");
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "presentation", "billboard"); attr(emitter, "capacity", "130"); attr(emitter, "burst", "0");
        attr(emitter, "rate", "10"); attr(emitter, "lifetime", "20"); attr(emitter, "size", "1");
        attr(emitter->first_child->as_element(), "size", "2 .5 1");
        auto *sheet = particle_sheet_assets(emitter).sheet; attr(sheet, "first", "3"); attr(sheet, "count", "1"); attr(sheet, "fps", "0");
        particle_rotation_curve(emitter, "0 1", "0 0 1.5707963267948966 0 0 1.5707963267948966");
        particle_curve(emitter, "particle-opacity-curve", "0 .001 1", "1 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 130));
        auto *image = snapshot(); ASSERT_NE(image, nullptr); pixel(image, 64, 64, 255, 255, 255);
        EXPECT_EQ(color_span(image, 3, 64), 16u); EXPECT_EQ(color_span(image, 3, 64, true), 64u);
        auto *owner = scene3d_particles(root); Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.count, 130u); EXPECT_EQ(view.gpu_readbacks, 0u);
        Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 129, &sample));
        EXPECT_EQ(sample.sequence, 129u); EXPECT_EQ(sample.frame, 3u); EXPECT_NEAR(sample.age, 0, 1e-10);
        scene3d_context_lost(root); pixel(snapshot(), 64, 64, 255, 255, 255);
    }
    void check_particle_velocity_drag(bool gpu) {
        particle_clock();
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "velocity", "2 1 0"); attr(emitter, "gravity", "0 -3 0"); attr(emitter, "drag", "2");
        particle_curve(emitter, "particle-velocity-curve", "0 1", "1 -2 .5 1 -2 .5");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *runtime = scene3d_runtime(root); auto *owner = scene3d_particles(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 6));
        Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
        Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        double decay = exp(-1.), travel = (1 - decay) / 2, acceleration = (.5 - travel) / 2;
        EXPECT_NEAR(sample.position.x, 2 * travel + .5, 3e-6);
        EXPECT_NEAR(sample.position.y, travel - 3 * acceleration - 1, 3e-6);
        EXPECT_NEAR(sample.position.z, .25, 3e-6);
        EXPECT_NEAR(sample.velocity.x, 2 * decay + 1, 3e-6);
        EXPECT_NEAR(sample.velocity.y, decay - 3 * travel - 2, 3e-6);
        EXPECT_NEAR(sample.velocity.z, .5, 3e-6);
        scene3d_context_lost(root);
        Scene3dParticleSample recovered; ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_NEAR(recovered.position.x, sample.position.x, 3e-6);
        EXPECT_NEAR(recovered.velocity.y, sample.velocity.y, 3e-6);
    }
    void check_particle_velocity_edits(bool gpu) {
        particle_clock();
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "velocity", "1 0 0");
        auto *curve = particle_curve(emitter, "particle-velocity-curve", "0 .2 .6 1", "0 0 0 2 0 0 -2 0 0 0 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *runtime = scene3d_runtime(root); auto *owner = scene3d_particles(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 7));
        Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
        Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, 1.25, 3e-6); EXPECT_NEAR(sample.velocity.x, 2, 3e-6);
        attr(curve, "values", "3 0 0 3 0 0 3 0 0 3 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, 1.25, 3e-6); EXPECT_NEAR(sample.velocity.x, 2, 3e-6);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, 1.65, 3e-6); EXPECT_NEAR(sample.velocity.x, 4, 3e-6);
        ASSERT_TRUE(emitter->remove_child(curve)); doc.advance_mutation_epoch();
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, 1.75, 3e-6); EXPECT_NEAR(sample.velocity.x, 1, 3e-6);
        ASSERT_TRUE(scene3d_seek(root, 9));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, .8, 3e-6); EXPECT_NEAR(sample.velocity.x, 1, 3e-6);
        EXPECT_EQ(sample.sequence, 0u);
    }
    void check_particle_velocity_world(bool gpu, bool world) {
        particle_clock();
        auto *parent = element("group", root); attr(parent, "position", ".5 -.25 0");
        attr(parent, "scale", "2 1 1"); attr(parent, "rotation", "0 0 1.5707963267948966");
        auto *emitter = particle_emitter("transport", "point", parent);
        attr(emitter, "backend", gpu ? "gpu" : "cpu"); attr(emitter, "space", world ? "world" : "local");
        attr(emitter, "velocity", "1 0 0");
        particle_curve(emitter, "particle-velocity-curve", "0 1", "1 0 0 1 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 6));
        auto *owner = scene3d_particles(root); Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, 1, 3e-6); EXPECT_NEAR(sample.position.y, world ? .75 : 0, 3e-6);
        EXPECT_NEAR(sample.velocity.x, world ? 1 : 2, 3e-6); EXPECT_NEAR(sample.velocity.y, world ? 2 : 0, 3e-6);
        attr(parent, "position", "100 0 0"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1)); scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, world ? 1.1 : 1.2, 3e-6);
        EXPECT_NEAR(sample.position.y, world ? .95 : 0, 3e-6);
    }
    void check_particle_velocity_pixels(bool gpu) {
        particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        particle_curve(emitter, "particle-velocity-curve", "0 1", "2 0 0 2 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1)); pixel(snapshot(), 64, 64, 255, 0, 0);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 5));
        pixel(snapshot(), 64, 64, 0, 0, 0, 0); pixel(snapshot(), 80, 64, 255, 0, 0);
        Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u); EXPECT_LE(view.lo.x, 1); EXPECT_GE(view.hi.x, 1);
        scene3d_context_lost(root); pixel(snapshot(), 80, 64, 255, 0, 0);
    }
    void check_particle_velocity_roundoff(bool negative, ParticleHistoryProfile profile = PARTICLE_HISTORY_VELOCITY) {
        DomElement *emitter;
        if (profile == PARTICLE_HISTORY_ANALYTIC) emitter = particle_analytic_stage();
        else { particle_clock(); emitter = particle_emitter(); attr(emitter, "backend", "gpu"); }
        attr(emitter, "lifetime", "1000");
        if (profile == PARTICLE_HISTORY_VELOCITY)
            particle_curve(emitter, "particle-velocity-curve", "0 1", negative ? "-1 0 0 -1 0 0" : "1 0 0 1 0 0");
        else {
            attr(emitter, "velocity", profile == PARTICLE_HISTORY_NOISE ? "1 0 0" : "765432.125 0 0");
            if (profile == PARTICLE_HISTORY_NOISE) particle_noise(emitter, "1e-30 0 0", "0");
        }
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), SCENE3D_PARTICLE_HISTORY_LIMIT));
        auto *owner = scene3d_particles(root); Scene3dEmitterView view; Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view)); EXPECT_EQ(view.gpu_readbacks, 0u);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_GT(fabs(sample.position.x), 400);
        EXPECT_LE(view.lo.x, sample.position.x); EXPECT_GE(view.hi.x, sample.position.x);
        scene3d_context_lost(root); Scene3dParticleSample recovered;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_FLOAT_EQ(recovered.position.x, sample.position.x);
    }
    DomElement *particle_sheet(DomElement *emitter, const char *mode = "lifetime") {
        auto *sheet = element("particle-sheet", emitter);
        attr(sheet, "columns", "2"); attr(sheet, "rows", "2"); attr(sheet, "mode", mode);
        return sheet;
    }
    struct ParticleSheetAssets { DomElement *sheet, *texture, *material; };
    ParticleSheetAssets particle_sheet_assets(DomElement *emitter, const char *mode = "fps",
                                              const char *file = "test/scene3d/assets/fidelity/colors.png") {
        auto *material = emitter->last_child->as_element(); attr(material, "color", "#ffffff");
        auto *texture = map_texture("atlas", file); attr(material, "texture", "atlas");
        return {particle_sheet(emitter, mode), texture, material};
    }
    struct ParticleShadowStage { DomElement *emitter, *geometry, *material; };
    ParticleShadowStage particle_shadow_stage(bool gpu, const char *size = ".8 .15 .1") {
        particle_clock(); mesh("plane", "#ff0000", "lambert");
        auto *sun = element("light", root); attr(sun, "type", "directional");
        attr(sun, "position", "3 0 3"); attr(sun, "cast-shadow", "true");
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "size", "1"); attr(emitter, "position", ".75 0 .75");
        auto *geometry = emitter->first_child->as_element(); attr(geometry, "type", "box"); attr(geometry, "size", size);
        return {emitter, geometry, emitter->last_child->as_element()};
    }
    void check_particle_billboard_shadow(bool gpu) {
        auto stage = particle_shadow_stage(gpu); attr(stage.geometry, "type", "plane"); attr(stage.geometry, "size", ".8 .4 1");
        attr(stage.emitter, "presentation", "billboard"); attr(stage.material, "side", "double");
        attr(stage.material, "alpha-mode", "mask"); attr(stage.material, "alpha-cutoff", ".5");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), 59, 64, 0, 0, 0);
        attr(stage.emitter, "cast-shadow", "false"); pixel(snapshot(), 59, 64, 218, 0, 0);
        attr(stage.emitter, "cast-shadow", "true"); ASSERT_NE(snapshot(), nullptr);
        Scene3dStats before, after; ASSERT_TRUE(scene3d_stats(root, &before));
        attr(camera, "position", "1 0 4"); auto *image = snapshot(); ASSERT_NE(image, nullptr);
        ASSERT_TRUE(scene3d_stats(root, &after)); EXPECT_EQ(after.shadow_passes, before.shadow_passes + 1);
        uint8_t current[128 * 128 * 4]; memcpy(current, image->pixels, sizeof(current));
        ASSERT_NE(snapshot(), nullptr); Scene3dStats repeated; ASSERT_TRUE(scene3d_stats(root, &repeated));
        EXPECT_EQ(repeated.shadow_passes, after.shadow_passes);
        Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), stage.emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u); EXPECT_NEAR(view.time, .1, 1e-12);
        scene3d_context_lost(root); image = snapshot(); ASSERT_NE(image, nullptr);
        EXPECT_EQ(memcmp(current, image->pixels, sizeof(current)), 0);
    }
    void check_particle_sheet_pixels(bool gpu) {
        particle_clock();
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        auto assets = particle_sheet_assets(emitter); attr(assets.sheet, "fps", "10");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        auto *image = snapshot(); pixel(image, 64, 64, 255, 0, 0);
        unsigned span = color_span(image, 3, 64);
        const unsigned expected[][3] = {{0, 255, 0}, {0, 0, 255}, {255, 255, 255}, {255, 0, 0}};
        for (unsigned frame = 0; frame < 4; frame++) {
            ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
            image = snapshot(); pixel(image, 64, 64, expected[frame][0], expected[frame][1], expected[frame][2]);
            EXPECT_EQ(color_span(image, 3, 64), span);
        }
        scene3d_context_lost(root); pixel(snapshot(), 64, 64, 255, 0, 0);
    }
    void check_particle_sheet_numeric(bool gpu) {
        particle_clock();
        DomElement *emitters[4], *sheets[4];
        const char *names[] = {"lifetime", "fps", "range", "random"};
        for (unsigned i = 0; i < 4; i++) {
            auto *emitter = emitters[i] = particle_emitter(names[i]); attr(emitter, "backend", gpu ? "gpu" : "cpu");
            auto *sheet = sheets[i] = particle_sheet(emitter, i ? "fps" : "lifetime");
            if (i) attr(sheet, "fps", i == 3 ? "0" : "7");
            if (i == 2) { attr(sheet, "first", "1"); attr(sheet, "count", "2"); attr(sheet, "loop", "false"); }
            if (i == 3) { attr(sheet, "random-start", "true"); attr(emitter, "burst", "8"); }
        }
        attr(emitters[0], "velocity", "1 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *owner = scene3d_particles(root); auto *runtime = scene3d_runtime(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 6));
        const unsigned expected[] = {1, 3, 2};
        Scene3dParticleSample sample;
        for (unsigned i = 0; i < 3; i++) {
            ASSERT_TRUE(scene3d_particles_sample(owner, emitters[i], 0, &sample)); EXPECT_EQ(sample.frame, expected[i]);
        }
        const unsigned seeded[] = {0, 0, 2, 3, 1, 3, 1, 1}; // seed UINT64_MAX, keyed channel 9
        for (unsigned i = 0; i < 8; i++) {
            ASSERT_TRUE(scene3d_particles_sample(owner, emitters[3], i, &sample)); EXPECT_EQ(sample.frame, seeded[i]);
        }
        ASSERT_TRUE(scene3d_runtime_step(runtime, 5));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitters[0], 0, &sample)); EXPECT_EQ(sample.frame, 2u);
        Scene3dEmitterView before, after; ASSERT_TRUE(scene3d_particles_view(owner, emitters[0], &before));
        attr(sheets[0], "cycles", "2"); attr(sheets[0], "columns", "4"); attr(sheets[0], "rows", "1");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, emitters[0], &after));
        EXPECT_EQ(after.sheet_columns, 2u); EXPECT_EQ(after.gpu_readbacks, before.gpu_readbacks);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitters[0], 0, &sample));
        EXPECT_EQ(sample.frame, 0u); EXPECT_NEAR(sample.position.x, 1.1, 2e-6);
        ASSERT_TRUE(scene3d_particles_view(owner, emitters[0], &after)); EXPECT_EQ(after.sheet_columns, 4u);
        if (!gpu) EXPECT_EQ(after.matrices[0].v[3], 0); // packing must not mutate the native affine matrix
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitters[0], 0, &sample)); EXPECT_EQ(sample.frame, 0u);
        ASSERT_TRUE(scene3d_seek(root, 6));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitters[0], 0, &sample));
        EXPECT_EQ(sample.frame, 2u); EXPECT_NEAR(sample.position.x, .5, 2e-6);
    }
    void check_particle_sheet_rows(bool gpu) {
        particle_clock();
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "capacity", "130"); attr(emitter, "burst", "130");
        auto *sheet = particle_sheet_assets(emitter, "lifetime").sheet; attr(sheet, "columns", "256"); attr(sheet, "rows", "256");
        attr(sheet, "first", "65535"); attr(sheet, "count", "1");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), 64, 64, 255, 255, 255);
        auto *owner = scene3d_particles(root); Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view)); EXPECT_EQ(view.gpu_readbacks, 0u);
        Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 129, &sample)); EXPECT_EQ(sample.frame, 65535u);
        scene3d_context_lost(root); pixel(snapshot(), 64, 64, 255, 255, 255);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 129, &sample)); EXPECT_EQ(sample.frame, 65535u);
    }
    void check_particle_sheet_shadow(bool gpu) {
        auto stage = particle_shadow_stage(gpu); auto *emitter = stage.emitter;
        attr(stage.material, "alpha-mode", "mask"); attr(stage.material, "alpha-cutoff", ".6");
        auto *sheet = particle_sheet_assets(emitter, "fps", "test/scene3d/assets/fidelity/layers.png").sheet; attr(sheet, "count", "2"); attr(sheet, "loop", "false");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1)); pixel(snapshot(), 59, 64, 218, 0, 0);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1)); pixel(snapshot(), 59, 64, 0, 0, 0);
        scene3d_context_lost(root); pixel(snapshot(), 59, 64, 0, 0, 0);
        attr(sheet, "first", "2"); attr(sheet, "count", "1"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1)); pixel(snapshot(), 59, 64, 218, 0, 0);
    }
    void check_particle_sheet_world(bool gpu) {
        particle_clock();
        auto *parent = element("group", root); attr(parent, "position", ".5 0 0");
        attr(parent, "scale", "2 1 1"); attr(parent, "rotation", "0 0 1.5707963267948966");
        auto *emitter = particle_emitter("world-sheet", "point", parent);
        attr(emitter, "backend", gpu ? "gpu" : "cpu"); attr(emitter, "space", "world");
        particle_sheet_assets(emitter);
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2)); pixel(snapshot(), 72, 64, 0, 255, 0);
        attr(parent, "position", "100 0 0"); pixel(snapshot(), 72, 64, 0, 255, 0);
        scene3d_context_lost(root); pixel(snapshot(), 72, 64, 0, 255, 0);
    }
    void check_particle_sheet_uv(bool gpu, bool inset, bool billboard = false) {
        particle_clock();
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu"); attr(emitter, "size", ".5");
        if (billboard) { attr(emitter, "presentation", "billboard"); attr(camera, "position", "4 0 0"); }
        auto assets = particle_sheet_assets(emitter); auto *texture = assets.texture; auto *sheet = assets.sheet; attr(sheet, "fps", "0");
        if (inset) {
            attr(texture, "min-filter", "9729"); attr(texture, "mag-filter", "9729");
        } else {
            buffer_quad("basic", emitter);
            auto *geometry = emitter->first_child->as_element();
            attr(geometry, "uvs", ".5 .5 .5 .5 .5 .5 .5 .5");
            // UV1 deliberately crosses a cell edge; ordinary image wrapping remains shared.
            attr(geometry, "uvs1", "1.5 .5 1.5 .5 1.5 .5 1.5 .5"); attr(texture, "uv-set", "1");
        }
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        if (inset) {
            auto *image = snapshot(); ASSERT_NE(image, nullptr);
            EXPECT_GT(((const uint8_t *)image->pixels)[64 * image->pitch + 70 * 4 + 1], 30);
            attr(sheet, "inset", ".4999");
        } else {
            pixel(snapshot(), 64, 64, 0, 255, 0);
            attr(texture, "uv-transform", "0 0 .5 0 0 .5");
        }
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), inset ? 70 : 64, 64, 255, 0, 0);
        scene3d_context_lost(root); pixel(snapshot(), inset ? 70 : 64, 64, 255, 0, 0);
    }
    void check_particle_color_opacity(bool gpu) {
        particle_clock();
        attr(root, "background", "#000000");
        auto *emitter = particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter->last_child->as_element(), "color", "#ffffff");
        particle_curve(emitter, "particle-color-curve", "0 1", "1 0 0 0 0 1");
        particle_curve(emitter, "particle-opacity-curve", "0 1", ".5 .5");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        // source-over is linear; the native display target encodes sRGB.
        pixel(snapshot(), 64, 64, srgb_byte(.5f), 0, 0);
        Scene3dStats stats; ASSERT_TRUE(scene3d_stats(root, &stats));
        EXPECT_EQ(stats.shader_programs, 0u); EXPECT_EQ(stats.shader_links, 0u);
    }
    void check_particle_color_values(bool gpu) {
        particle_clock();
        auto *emitter = particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu"); attr(emitter, "velocity", "1 0 0");
        auto *color = particle_curve(emitter, "particle-color-curve", "0 .25 1", "1 0 0 0 1 0 0 0 1");
        auto *opacity = particle_curve(emitter, "particle-opacity-curve", "0 .5 1", "1 .5 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *runtime = scene3d_runtime(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 6));
        auto *owner = scene3d_particles(root);
        Scene3dEmitterView before, edited;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        EXPECT_EQ(before.gpu_readbacks, 0u);
        Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_FLOAT_EQ(sample.color[0], 0); EXPECT_FLOAT_EQ(sample.color[1], 1);
        EXPECT_FLOAT_EQ(sample.color[2], 0); EXPECT_FLOAT_EQ(sample.color[3], .75);
        EXPECT_NEAR(sample.position.x, .5, 1e-6);
        attr(color, "values", "0 0 1 0 0 1 0 0 1"); attr(opacity, "values", ".25 .25 .25");
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &edited));
        EXPECT_EQ(edited.time, before.time); EXPECT_EQ(edited.sequence, before.sequence);
        EXPECT_EQ(edited.gpu_readbacks, before.gpu_readbacks); // curve edits need no motion checkpoint
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_FLOAT_EQ(sample.color[1], 1); // an admitted curve waits for its next fixed tick
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_FLOAT_EQ(sample.color[1], 0); EXPECT_FLOAT_EQ(sample.color[2], 1);
        EXPECT_FLOAT_EQ(sample.color[3], .25); EXPECT_NEAR(sample.position.x, .6, 1e-6);
        ASSERT_TRUE(scene3d_seek(root, 6));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_FLOAT_EQ(sample.color[2], 1); EXPECT_FLOAT_EQ(sample.color[3], .25);
        EXPECT_EQ(sample.sequence, 0u); EXPECT_NEAR(sample.age, .5, 1e-12);
    }
    void check_particle_color_order(bool gpu, unsigned capacity = 8, bool sheet = false, bool billboard = false) {
        particle_clock();
        attr(root, "background", "#000000");
        auto *emitter = particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        if (billboard) attr(emitter, "presentation", "billboard");
        char text[32]; snprintf(text, sizeof(text), "%u", capacity); attr(emitter, "capacity", text);
        attr(emitter, "burst", "0"); attr(emitter, "rate", "10"); attr(emitter, "lifetime", "1");
        attr(emitter, "velocity", "0 0 2"); attr(emitter, "size", ".5");
        auto *material = emitter->last_child->as_element();
        attr(material, "color", "#ffffff"); attr(material, "side", "double");
        if (sheet) {
            particle_sheet_assets(emitter);
        } else
            particle_curve(emitter, "particle-color-curve", "0 .1 1", "1 0 0 0 0 1 0 0 1");
        particle_curve(emitter, "particle-opacity-curve", "0 1", ".5 .5");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
        // the older colored particle is nearer than the newborn red particle.
        pixel(snapshot(), 64, 64, srgb_byte(.25f), sheet ? srgb_byte(.5f) : 0, sheet ? 0 : srgb_byte(.5f));
        Scene3dStats first, repeated;
        ASSERT_TRUE(scene3d_stats(root, &first)); EXPECT_GT(first.particle_sort_passes, 0u);
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
        ASSERT_NE(snapshot(), nullptr); ASSERT_TRUE(scene3d_stats(root, &repeated));
        EXPECT_EQ(repeated.particle_sort_passes, first.particle_sort_passes);
        attr(camera, "position", "0 0 -4");
        pixel(snapshot(), 64, 64, srgb_byte(.5f), sheet ? srgb_byte(.25f) : 0, sheet ? 0 : srgb_byte(.25f));
        scene3d_context_lost(root);
        pixel(snapshot(), 64, 64, srgb_byte(.5f), sheet ? srgb_byte(.25f) : 0, sheet ? 0 : srgb_byte(.25f));
        ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
    }
    void check_particle_maximum_storage(bool gpu, bool sheet = false, bool velocity = false, bool billboard = false) {
    particle_clock(); attr(root, "background", "#000000");
    auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
    if (billboard) attr(emitter, "presentation", "billboard");
    attr(emitter, "capacity", "16384"); attr(emitter, "burst", "0"); attr(emitter, "rate", "40960");
    attr(emitter, "size", ".00001");
    particle_curve(emitter, "particle-color-curve", "0 1", "1 .5 .25 1 .5 .25");
    particle_curve(emitter, "particle-opacity-curve", "0 1", ".5 .5");
    if (velocity) particle_curve(emitter, "particle-velocity-curve", "0 1", ".25 0 0 .25 0 0");
    if (sheet) {
        auto *control = particle_sheet(emitter); attr(control, "columns", "256"); attr(control, "rows", "256");
        attr(control, "first", "65535"); attr(control, "count", "1");
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *runtime = scene3d_runtime(root); ASSERT_TRUE(scene3d_runtime_step(runtime, 4));
    ASSERT_NE(snapshot(), nullptr);
    Scene3dStats before, after; ASSERT_TRUE(scene3d_stats(root, &before));
    EXPECT_EQ(before.particle_sort_passes, 106u);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1)); ASSERT_NE(snapshot(), nullptr);
    ASSERT_TRUE(scene3d_stats(root, &after));
    EXPECT_EQ(after.particle_sort_passes - before.particle_sort_passes, 106u);
    EXPECT_EQ(after.graphics.resources, before.graphics.resources);
    EXPECT_EQ(after.graphics.allocated_bytes, before.graphics.allocated_bytes);
    auto *owner = scene3d_particles(root); Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.live, SCENE3D_INSTANCE_LIMIT); EXPECT_EQ(view.gpu_readbacks, 0u);
    Scene3dParticleSample sample;
    scene3d_context_lost(root); ASSERT_NE(snapshot(), nullptr);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, SCENE3D_INSTANCE_LIMIT - 1, &sample));
    EXPECT_EQ(sample.sequence, SCENE3D_INSTANCE_LIMIT - 1);
    EXPECT_EQ(sample.frame, sheet ? 65535u : 0u);
    EXPECT_NEAR(sample.velocity.x, velocity ? .25 : 0, 3e-6);
    const float expected[] = {1, .5, .25, .5};
    for (unsigned c = 0; c < 4; c++) EXPECT_FLOAT_EQ(sample.color[c], expected[c]);
    }
    void check_particle_color_material(bool gpu, const char *mode, const char *cutoff, bool drawn) {
        particle_clock(); attr(root, "background", "#000000");
        auto *emitter = particle_emitter(); attr(emitter, "backend", gpu ? "gpu" : "cpu");
        auto *material = emitter->last_child->as_element(); attr(material, "alpha-mode", mode);
        if (cutoff) attr(material, "alpha-cutoff", cutoff);
        particle_curve(emitter, "particle-opacity-curve", "0 1", ".5 .5");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), 64, 64, drawn ? 255 : 0, 0, 0);
        Scene3dStats stats; ASSERT_TRUE(scene3d_stats(root, &stats)); EXPECT_EQ(stats.particle_sort_passes, 0u);
    }
    DomElement *particle_noise(DomElement *emitter, const char *strength = "2 4 8", const char *frequency = "2") {
        auto *noise = element("particle-noise", emitter);
        attr(noise, "strength", strength);
        attr(noise, "frequency", frequency);
        return noise;
    }
    void check_particle_noise_constant(bool gpu) {
        particle_clock();
        auto *emitter = particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "velocity", "1 2 3");
        attr(emitter, "gravity", "0 -10 0");
        attr(emitter, "drag", "2");
        particle_noise(emitter, "2 4 8", "0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
        Scene3dEmitterView view;
        auto *owner = scene3d_particles(root);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
        Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        // frozen seed UINT64_MAX / sequence 0 / interval 0 / axis channels 9..11.
        const double acceleration[] = {.7168843746185303, -8.30605936050415, -7.489660263061523};
        double decay = exp(-.4), travel = (1 - decay) / 2, gravity_travel = (.2 - travel) / 2;
        const float position[] = {sample.position.x, sample.position.y, sample.position.z};
        const float velocity[] = {sample.velocity.x, sample.velocity.y, sample.velocity.z};
        for (unsigned c = 0; c < 3; c++) {
            EXPECT_NEAR(position[c], (c + 1) * travel + acceleration[c] * gravity_travel, 2e-6);
            EXPECT_NEAR(velocity[c], (c + 1) * decay + acceleration[c] * travel, 2e-6);
        }
    }
    void check_particle_noise_temporal(bool gpu, bool world) {
        particle_clock();
        auto *frame = element("group", root);
        attr(frame, "position", ".5 -.25 .125");
        attr(frame, "rotation", "0 0 1.5707963267948966");
        attr(frame, "scale", "2 3 1");
        auto *emitter = particle_emitter("noise", "point", frame);
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "space", world ? "world" : "local");
        attr(emitter, "burst", "2");
        auto *noise = particle_noise(emitter);
        ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
        auto *owner = scene3d_particles(root);
        auto *runtime = scene3d_runtime(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 2));
        attr(frame, "position", "100 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 4));
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
        // independently frozen keyed endpoints integrated at ages 0,.1,.2,.3,.4.
        const double positions[][3] = {{.05446336758613586, .06427674428939815, -.7337132643127442},
                                       {.03423255895614624, -.18979718461990358, -.4633358212280274}};
        const double velocities[][3] = {{.09457447528839108, -.2601305484771731, -2.2246028900146486},
                                        {.02410502433776851, -.5215282917022704, -1.7782043457031254}};
        const double offset[] = {world ? .5 : 0, world ? -.25 : 0, world ? .125 : 0};
        Scene3dParticleSample samples[2];
        ASSERT_TRUE(scene3d_particles_samples(owner, emitter, 0, 2, samples));
        for (unsigned i = 0; i < 2; i++) {
            const auto &sample = samples[i];
            EXPECT_EQ(sample.sequence, i);
            EXPECT_NEAR(sample.position.x, positions[i][0] + offset[0], 3e-6);
            EXPECT_NEAR(sample.position.y, positions[i][1] + offset[1], 3e-6);
            EXPECT_NEAR(sample.position.z, positions[i][2] + offset[2], 3e-6);
            EXPECT_NEAR(sample.velocity.x, velocities[i][0], 3e-6);
            EXPECT_NEAR(sample.velocity.y, velocities[i][1], 3e-6);
            EXPECT_NEAR(sample.velocity.z, velocities[i][2], 3e-6);
            EXPECT_GE(sample.position.x, view.lo.x); EXPECT_LE(sample.position.x, view.hi.x);
            EXPECT_GE(sample.position.y, view.lo.y); EXPECT_LE(sample.position.y, view.hi.y);
            EXPECT_GE(sample.position.z, view.lo.z); EXPECT_LE(sample.position.z, view.hi.z);
        }
        scene3d_context_lost(root);
        Scene3dParticleSample recovered;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_NEAR(recovered.position.z, samples[0].position.z, 3e-6);
        attr(noise, "strength", "0 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_FLOAT_EQ(recovered.position.z, samples[0].position.z);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_NEAR(recovered.position.z, samples[0].position.z + .1 * samples[0].velocity.z, 3e-6);
        ASSERT_TRUE(scene3d_seek(root, 7));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_EQ(recovered.sequence, 0u);
        EXPECT_FLOAT_EQ(recovered.position.x, world ? 100 : 0);
        EXPECT_FLOAT_EQ(recovered.position.z, 0);
    }
    void check_particle_noise_pixels(bool gpu) {
        particle_clock();
        auto *emitter = particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        particle_noise(emitter, "60 0 0", "0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), 64, 64, 255, 0, 0);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
        pixel(snapshot(), 64, 64, 0, 0, 0, 0);
        pixel(snapshot(), 80, 64, 255, 0, 0);
        scene3d_context_lost(root);
        pixel(snapshot(), 80, 64, 255, 0, 0);
    }
    void check_particle_noise_insertion(bool gpu) {
        particle_clock();
        auto *emitter = particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu"); attr(emitter, "velocity", "1 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *runtime = scene3d_runtime(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 3));
        auto *noise = particle_noise(emitter, "2 0 0", "0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *owner = scene3d_particles(root);
        Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, .2, 2e-6);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, .30358442187309265, 2e-6);
        EXPECT_NEAR(sample.velocity.x, 1.071688437461853, 2e-6);
        ASSERT_TRUE(emitter->remove_child(noise)); doc.advance_mutation_epoch();
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, .410753265619278, 2e-6);
        EXPECT_EQ(sample.sequence, 0u);
    }
    void check_particle_rotation_samples(bool gpu, bool world) {
        particle_clock();
        auto *frame = element("group", root);
        attr(frame, "position", ".5 -.25 .125");
        attr(frame, "scale", "2 1 3");
        attr(frame, "rotation", "0 0 1.5707963267948966");
        auto *emitter = particle_emitter("turning", "point", world ? frame : root);
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "space", world ? "world" : "local");
        auto *curve = particle_rotation_curve(emitter);
        auto *size = element("particle-size-curve", emitter);
        attr(size, "times", "0 1");
        attr(size, "values", "1 3");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *owner = scene3d_particles(root);
        auto *runtime = scene3d_runtime(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 6));
        Scene3dEmitterView view, retained;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
        EXPECT_TRUE(view.rotating);
        Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.rotation.x, 1.5, 2e-6);
        EXPECT_NEAR(sample.rotation.y, -3.5, 2e-6);
        EXPECT_NEAR(sample.rotation.z, 5, 2e-6);
        EXPECT_NEAR(sample.size, .375, 1e-6);
        EXPECT_NEAR(sample.age, .5, 1e-12);
        if (!gpu) {
            // independently apply Rz, then Ry, then Rx to one asymmetric point.
            const double x = .3, y = .2, z = -.1;
            double zx = cos(5) * x - sin(5) * y, zy = sin(5) * x + cos(5) * y;
            double yx = cos(-3.5) * zx + sin(-3.5) * z, yz = -sin(-3.5) * zx + cos(-3.5) * z;
            double rx = yx, ry = cos(1.5) * zy - sin(1.5) * yz, rz = sin(1.5) * zy + cos(1.5) * yz;
            auto placed = scene3d_point(view.matrices[0], {.3f, .2f, -.1f});
            EXPECT_NEAR(placed.x, world ? .5 - ry * .375 : rx * .375, 1e-6);
            EXPECT_NEAR(placed.y, world ? -.25 + 2 * rx * .375 : ry * .375, 1e-6);
            EXPECT_NEAR(placed.z, world ? .125 + 3 * rz * .375 : rz * .375, 1e-6);
        }
        ASSERT_NE(snapshot(), nullptr);
        Scene3dStats before, after;
        ASSERT_TRUE(scene3d_stats(root, &before));
        attr(curve, "values", "0 0 -1 0 0 -1 0 0 -1 0 0 -1");
        attr(frame, "position", "100 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &retained));
        EXPECT_EQ(retained.time, view.time);
        EXPECT_EQ(retained.sequence, view.sequence);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.rotation.z, 5, 2e-6); // compatible edits apply at the next fixed tick
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_FLOAT_EQ(sample.rotation.x, 0);
        EXPECT_FLOAT_EQ(sample.rotation.y, 0);
        EXPECT_FLOAT_EQ(sample.rotation.z, -1);
        EXPECT_NEAR(sample.age, .6, 1e-12);
        EXPECT_EQ(sample.sequence, 0u);
        EXPECT_NEAR(sample.position.x, world ? .5 : 0, 1e-6);
        ASSERT_NE(snapshot(), nullptr);
        ASSERT_TRUE(scene3d_stats(root, &after));
        EXPECT_EQ(after.graphics.resources, before.graphics.resources);
        EXPECT_EQ(after.graphics.gpu_bytes, before.graphics.gpu_bytes);
        scene3d_context_lost(root);
        Scene3dParticleSample recovered;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_FLOAT_EQ(recovered.rotation.z, sample.rotation.z);
        EXPECT_FLOAT_EQ(recovered.position.x, sample.position.x);
        ASSERT_TRUE(scene3d_seek(root, 7));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_FLOAT_EQ(recovered.rotation.z, -1);
        EXPECT_EQ(recovered.sequence, sample.sequence);
        EXPECT_NEAR(recovered.age, .6, 1e-12);
        EXPECT_NEAR(recovered.position.x, world ? 100 : 0, 1e-6);
    }
    void check_particle_rotation_rows(bool gpu, bool velocity = false) {
        particle_clock();
        auto *emitter = particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "capacity", "130");
        attr(emitter, "burst", "130");
        auto *curve = element("particle-rotation-curve", emitter);
        auto *times = strbuf_new(), *values = strbuf_new(), *colors = strbuf_new(), *opacity = strbuf_new();
        ASSERT_NE(times, nullptr);
        ASSERT_NE(values, nullptr); ASSERT_NE(colors, nullptr); ASSERT_NE(opacity, nullptr);
        for (unsigned i = 0; i < 16; i++) {
            strbuf_append_format(times, "%.9g ", (double)i / 15);
            strbuf_append_format(values, "%g %g %g ", (double)i, -2.0 * i, 3.0 * i);
            strbuf_append_str(colors, ".2 .4 .6 "); strbuf_append_str(opacity, ".5 ");
        }
        attr(curve, "times", times->str);
        attr(curve, "values", values->str);
        particle_curve(emitter, "particle-color-curve", times->str, colors->str);
        particle_curve(emitter, "particle-opacity-curve", times->str, opacity->str);
        if (velocity) particle_curve(emitter, "particle-velocity-curve", times->str, values->str);
        strbuf_free(colors); strbuf_free(opacity);
        strbuf_free(times);
        strbuf_free(values);
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 11));
        auto *owner = scene3d_particles(root);
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
        EXPECT_EQ(view.gpu_bytes, gpu ? 256u * SCENE3D_PARTICLE_GPU_SLOT_BYTES : 0u);
        Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 129, &sample));
        EXPECT_EQ(sample.sequence, 129u);
        EXPECT_NEAR(sample.rotation.x, 7.5, 2e-5);
        EXPECT_NEAR(sample.rotation.y, -15, 2e-5);
        if (velocity) {
            EXPECT_NEAR(sample.velocity.x, 7.5, 3e-5);
            EXPECT_NEAR(sample.position.x, 3.375, 3e-5);
        }
        EXPECT_NEAR(sample.rotation.z, 22.5, 2e-5);
        const float expected[] = {.2f, .4f, .6f, .5f};
        for (unsigned c = 0; c < 4; c++) EXPECT_NEAR(sample.color[c], expected[c], 1e-6);
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 129, &sample));
        EXPECT_NEAR(sample.rotation.z, 22.5, 2e-5);
    }
    void check_particle_rotation_offset_bounds(bool gpu) {
        particle_clock();
        auto *emitter = particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "size", "1");
        attr(emitter, "position", "-6 0 0");
        auto *geometry = emitter->first_child->as_element();
        attr(geometry, "type", "buffer");
        attr(geometry, "positions", "0 6 0 .5 6 0 0 7 0");
        auto *curve = particle_rotation_curve(emitter, "0 1", "0 0 -1.5707963267948966 0 0 -1.5707963267948966");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), 67, 65, 255, 0, 0);
        attr(curve, "values", "0 0 0 0 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
        EXPECT_TRUE(view.rotating);
        pixel(snapshot(), 67, 65, 255, 0, 0);
        scene3d_context_lost(root);
        pixel(snapshot(), 67, 65, 255, 0, 0);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
        EXPECT_FALSE(view.rotating);
        pixel(snapshot(), 67, 65, 0, 0, 0, 0);
    }
    void check_particle_rotation_shadows(bool gpu, bool opacity = false) {
        auto stage = particle_shadow_stage(gpu);
        auto *emitter = stage.emitter, *geometry = stage.geometry;
        if (opacity) {
            attr(geometry->next_sibling->as_element(), "alpha-mode", "mask");
            attr(geometry->next_sibling->as_element(), "alpha-cutoff", ".6");
            particle_curve(emitter, "particle-opacity-curve", "0 .05 1", "1 0 0");
        } else
            particle_rotation_curve(emitter, "0 .05 1", "0 0 0 0 0 1.5707963267948966 0 0 1.5707963267948966");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), 59, 64, 0, 0, 0);
        pixel(snapshot(), 64, 59, 218, 0, 0);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), 59, 64, 218, 0, 0);
        pixel(snapshot(), 64, 59, opacity ? 218 : 0, 0, 0);
        scene3d_context_lost(root);
        pixel(snapshot(), 64, 59, opacity ? 218 : 0, 0, 0);
    }
    void check_particle_rotation_bridge(bool gpu) {
        ASSERT_NE(load_page("test/scene3d/particles-cpu.html"), nullptr);
        ASSERT_FALSE(
            item_is_error(run_js(gpu ? "configureParticleRotation('gpu')" : "configureParticleRotation('cpu')")));
        ASSERT_FALSE(item_is_error(run_js("particleRequest('step',3)")));
        pump_js();
        ASSERT_FALSE(item_is_error(run_js("particleRequest('read')")));
        pump_js();
        EXPECT_TRUE(
            ItemReader(run_js("Math.abs(particleResult.emitters[0].samples[0].rotation[2]-Math.PI/2)<1e-6").to_const())
                .asBool());
        ASSERT_FALSE(
            item_is_error(run_js("particleResult.emitters[0].samples[0].rotation[2]=999;particleRequest('read')")));
        pump_js();
        EXPECT_TRUE(
            ItemReader(run_js("Math.abs(particleResult.emitters[0].samples[0].rotation[2]-Math.PI/2)<1e-6").to_const())
                .asBool());
        ASSERT_FALSE(item_is_error(run_js("particleRequest('seek',.3)")));
        pump_js();
        ASSERT_FALSE(item_is_error(run_js("particleRequest('read')")));
        pump_js();
        EXPECT_TRUE(ItemReader(run_js("particleResult.emitters[0].live===1n&&Math.abs(particleResult.emitters[0]."
                                      "samples[0].rotation[2]-Math.PI/2)<1e-6")
                                   .to_const())
                        .asBool());
    }
    void check_particle_rotation_pixels(bool gpu) {
        particle_clock();
        auto *emitter = particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "size", "1");
        attr(emitter->first_child->as_element(), "size", "2 .25 1");
        particle_rotation_curve(emitter, "0 .1 1", "0 0 0 0 0 1.5707963267948966 0 0 1.5707963267948966");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *runtime = scene3d_runtime(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        pixel(snapshot(), 76, 64, 255, 0, 0);
        pixel(snapshot(), 64, 52, 0, 0, 0, 0);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 2));
        pixel(snapshot(), 76, 64, 0, 0, 0, 0);
        pixel(snapshot(), 64, 52, 255, 0, 0);
        scene3d_context_lost(root);
        pixel(snapshot(), 64, 52, 255, 0, 0);
    }
    DomElement *particle_surface_geometry(const char *id = "emission-surface") {
        auto *geometry = element("geometry", root);
        attr(geometry, "id", id);
        attr(geometry, "type", "buffer");
        attr(geometry, "positions", "-2 0 0 -1 0 0 -2 1 0 1 0 0 3 0 0 1 2 0");
        attr(geometry, "indices", "0 1 2 3 4 5");
        return geometry;
    }
    void particle_surface_offset(DomElement *geometry, float offset) {
        char positions[256];
        snprintf(positions, sizeof(positions), "%g 0 0 %g 0 0 %g 1 0 %g 0 0 %g 0 0 %g 2 0", offset - 2, offset - 1,
                 offset - 2, offset + 1, offset + 3, offset + 1);
        attr(geometry, "positions", positions);
    }
    void particle_surface_repeated_faces(DomElement *geometry, bool alternate = false) {
        attr(geometry, "positions", "0 0 0 1 0 0 0 1 0");
        auto *indices = strbuf_new();
        ASSERT_NE(indices, nullptr);
        for (unsigned i = 0; i < 4096; i++)
            strbuf_append_str(indices, alternate && i % 2 ? "0 2 1 " : "0 1 2 ");
        attr(geometry, "indices", indices->str);
        strbuf_free(indices);
    }
    DomElement *particle_surface_emitter(bool gpu) {
        auto *emitter = particle_emitter("surface-sparks", "mesh");
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "surface", "emission-surface");
        return emitter;
    }
    void check_particle_surface_versions(bool gpu) {
        particle_clock();
        attr(camera, "type", "orthographic");
        attr(camera, "view_height", "8");
        auto *geometry = particle_surface_geometry();
        auto *emitter = particle_surface_emitter(gpu);
        attr(emitter, "normal-speed", "2");
        ASSERT_NE(snapshot(), nullptr);
        auto *owner = scene3d_particles(root);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        Scene3dParticleSample initial, old, recent;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &initial));
        Scene3dEmitterView before, after;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        particle_surface_offset(geometry, 10);
        attr(emitter, "rate", "10");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.surface_versions, 2u);
        EXPECT_EQ(after.surface_triangles, 4u);
        EXPECT_EQ(after.gpu_readbacks, before.gpu_readbacks);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &old));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 1, &recent));
        EXPECT_FLOAT_EQ(old.position.x, initial.position.x);
        EXPECT_FLOAT_EQ(old.position.y, initial.position.y);
        EXPECT_NEAR(old.position.z, .2, 1e-6);
        EXPECT_GT(recent.position.x, 8);
        unsigned x = (unsigned)floor(64 + old.position.x * 16), y = (unsigned)floor(64 - old.position.y * 16);
        pixel(snapshot(), x, y, 255, 0, 0);
        scene3d_context_lost(root);
        pixel(snapshot(), x, y, 255, 0, 0);
        Scene3dParticleSample recovered;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_FLOAT_EQ(recovered.position.x, old.position.x);
        EXPECT_FLOAT_EQ(recovered.position.y, old.position.y);
        char diagnostic[256] = {};
        auto *candidate = scene3d_particles_replay(owner, 2, .1, diagnostic, sizeof(diagnostic));
        ASSERT_NE(candidate, nullptr) << diagnostic;
        ASSERT_TRUE(scene3d_particles_sample(candidate, emitter, 0, &recovered));
        EXPECT_GT(recovered.position.x, 8);
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(candidate, emitter, 0, &recovered));
        EXPECT_GT(recovered.position.x, 8);
        scene3d_particles_destroy(candidate);
        ASSERT_TRUE(scene3d_seek(root, 2));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_GT(recovered.position.x, 8);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.surface_versions, 1u);
    }
    void check_particle_surface_version_budget(bool gpu) {
        particle_clock();
        auto *geometry = particle_surface_geometry();
        auto *emitter = particle_surface_emitter(gpu);
        attr(emitter, "capacity", "16");
        attr(emitter, "lifetime", "10");
        auto *owner = (Scene3dParticles *)nullptr;
        for (unsigned version = 0; version < 8; version++) {
            particle_surface_offset(geometry, version * 10);
            if (version)
                attr(emitter, "rate", "10");
            ASSERT_NE(scene3d_prepare_animations(root), nullptr);
            owner = scene3d_particles(root);
            ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        }
        Scene3dEmitterView before, after;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        ASSERT_EQ(before.surface_versions, 8u);
        ASSERT_EQ(before.live, 8u);
        particle_surface_offset(geometry, 80);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.time, before.time);
        EXPECT_EQ(after.sequence, before.sequence);
        EXPECT_EQ(after.surface_versions, before.surface_versions);
        scene3d_context_lost(root);
        Scene3dParticleSample retained;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &retained));
        EXPECT_LT(retained.position.x, 4);
        particle_surface_offset(geometry, 70);
        attr(emitter, "emitting", "false");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 100));
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.live, 0u);
        EXPECT_EQ(after.surface_versions, 1u);
        particle_surface_offset(geometry, 80);
        attr(emitter, "emitting", "true");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &retained));
        EXPECT_GT(retained.position.x, 78);
        EXPECT_LT(retained.position.x, 84);
    }
    void check_particle_surface_births(bool gpu) {
        particle_clock();
        particle_surface_geometry();
        auto *emitter = particle_surface_emitter(gpu);
        attr(emitter, "normal-speed", "2");
        attr(emitter, "capacity", "4096");
        attr(emitter, "burst", "4096");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *owner = scene3d_particles(root);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.live, 4096u);
        EXPECT_EQ(view.gpu_readbacks, 0u);
        unsigned right = 0;
        double mean_x = 0, mean_y = 0, square_x = 0, product = 0;
        for (unsigned first = 0; first < 4096; first += 64) {
            Scene3dParticleSample samples[64];
            ASSERT_TRUE(scene3d_particles_samples(owner, emitter, first, 64, samples));
            for (const auto &sample : samples) {
                bool large = sample.position.x >= 1;
                double x = sample.position.x - (large ? 1 : -2), y = sample.position.y;
                double edge = large ? 2 : 1;
                EXPECT_GE(x, -1e-6);
                EXPECT_GE(y, -1e-6);
                EXPECT_LE(x + y, edge + 1e-6);
                EXPECT_FLOAT_EQ(sample.position.z, 0);
                EXPECT_FLOAT_EQ(sample.velocity.z, 2);
                right += large;
                x /= edge;
                y /= edge;
                mean_x += x;
                mean_y += y;
                square_x += x * x;
                product += x * y;
            }
        }
        // the second triangle has four times the area, independently of its vertex count.
        EXPECT_NEAR((double)right / 4096, .8, .025);
        // independent moments of a uniform unit right triangle expose biased in-triangle draws.
        EXPECT_NEAR(mean_x / 4096, 1.0 / 3, .015);
        EXPECT_NEAR(mean_y / 4096, 1.0 / 3, .015);
        EXPECT_NEAR(square_x / 4096, 1.0 / 6, .012);
        EXPECT_NEAR(product / 4096, 1.0 / 12, .008);
    }
    DomElement *particle_world_emitter(bool gpu, DomElement *parent = nullptr, const char *shape = "point") {
        auto *emitter = particle_emitter("world-sparks", shape, parent);
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "space", "world");
        return emitter;
    }
    void check_particle_world_births(bool gpu) {
        particle_clock();
        auto *parent = element("group", root);
        attr(parent, "position", "-.5 0 0");
        attr(parent, "rotation", "0 0 1.5707963267948966");
        attr(parent, "scale", "2 1 1");
        auto *emitter = particle_world_emitter(gpu, parent);
        attr(emitter, "velocity", "1 0 0");
        attr(emitter, "gravity", "0 -10 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *owner = scene3d_particles(root);
        auto *runtime = scene3d_runtime(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        attr(parent, "position", "100 0 0");
        attr(parent, "rotation", "0 0 0");
        attr(parent, "scale", "4 2 1");
        attr(emitter, "rate", "10");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        pixel(snapshot(), 56, 62, 255, 0, 0);
        pixel(snapshot(), 56, 55, 255, 0, 0);
        pixel(snapshot(), 62, 62, 0, 0, 0, 0);
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.live, 2u);
        EXPECT_TRUE(view.world);
        EXPECT_EQ(view.gpu_bytes, gpu ? 8u * SCENE3D_PARTICLE_GPU_SLOT_BYTES : 0u);
        EXPECT_EQ(view.gpu_readbacks, 0u);
        Scene3dParticleSample samples[2];
        ASSERT_TRUE(scene3d_particles_samples(owner, emitter, 0, 2, samples));
        EXPECT_NEAR(samples[0].position.x, -.5, 1e-5);
        EXPECT_NEAR(samples[0].position.y, .15, 1e-5);
        EXPECT_NEAR(samples[0].velocity.x, 0, 1e-5);
        EXPECT_NEAR(samples[0].velocity.y, 1, 1e-5);
        EXPECT_NEAR(samples[1].position.x, 100, 1e-5);
        EXPECT_NEAR(samples[1].velocity.x, 4, 1e-5);
        EXPECT_NEAR(samples[1].velocity.y, 0, 1e-5);
    }
    void check_particle_world_replay(bool gpu) {
        particle_clock();
        auto *body = element("rigid-body", root);
        attr(body, "id", "particle-carrier");
        attr(body, "type", "kinematic-velocity");
        attr(body, "linear-velocity", "1 0 0");
        auto *frame = element("group", body);
        attr(frame, "id", "particle-frame");
        auto *emitter = particle_world_emitter(gpu, frame);
        attr(emitter, "burst", "0");
        attr(emitter, "rate", "10");
        auto *track = layer_track("move-frame", "particle-frame.position", "0 0 0 0 1 0");
        attr(track->parent->as_element(), "autoplay", "true");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *owner = scene3d_particles(root);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
        Scene3dMatrix before, after;
        ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), body, &before));
        char diagnostic[256] = {};
        auto *candidate = scene3d_particles_replay(owner, 5, .1, diagnostic, sizeof(diagnostic));
        ASSERT_NE(candidate, nullptr) << diagnostic;
        EXPECT_TRUE(scene3d_particles_replay_current(owner, candidate));
        EXPECT_FALSE(scene3d_particles_adopt(owner, candidate));
        for (unsigned i = 0; i < 5; i++) {
            Scene3dParticleSample sample;
            ASSERT_TRUE(scene3d_particles_sample(candidate, emitter, i, &sample));
            EXPECT_NEAR(sample.position.x, (i + 1) * .1, 1e-5);
            EXPECT_NEAR(sample.position.y, (i + 1) * .1, 1e-5);
        }
        ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), body, &after));
        EXPECT_FLOAT_EQ(after.v[12], before.v[12]);
        scene3d_context_lost(root);
        Scene3dParticleSample recovered;
        ASSERT_TRUE(scene3d_particles_sample(candidate, emitter, 4, &recovered));
        EXPECT_NEAR(recovered.position.x, .5, 1e-5);
        scene3d_particles_destroy(candidate);
        ASSERT_TRUE(scene3d_seek(root, 5)) << scene3d_diagnostic(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 4, &recovered));
        EXPECT_NEAR(recovered.position.x, .5, 1e-5);
        EXPECT_NEAR(recovered.position.y, .5, 1e-5);
        ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), body, &after));
        EXPECT_NEAR(after.v[12], .5, 1e-5);
    }
    void check_particle_world_motion_edits(bool gpu) {
        particle_clock();
        auto *emitter = particle_world_emitter(gpu);
        attr(emitter, "position", ".5 0 0");
        attr(emitter, "velocity", "1 0 0");
        ASSERT_NE(snapshot(), nullptr);
        auto *owner = scene3d_particles(root);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
        attr(emitter, "position", "100 0 0");
        attr(emitter, "gravity", "0 -2 0");
        attr(emitter, "drag", "1");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        Scene3dEmitterView before, after;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        EXPECT_EQ(before.gpu_readbacks, gpu ? 2u : 0u);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
        pixel(snapshot(), 78, 64, 255, 0, 0);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.gpu_readbacks, before.gpu_readbacks);
        Scene3dParticleSample sample, recovered;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, .7 + 1 - exp(-.2), 2e-6);
        EXPECT_NEAR(sample.position.y, -2 * (.2 - 1 + exp(-.2)), 2e-6);
        scene3d_context_lost(root);
        pixel(snapshot(), 78, 64, 255, 0, 0);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_FLOAT_EQ(recovered.position.x, sample.position.x);
        EXPECT_FLOAT_EQ(recovered.position.y, sample.position.y);
        attr(emitter, "space", "local");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.live, 0u);
        EXPECT_EQ(after.sequence, 0u);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_FLOAT_EQ(recovered.position.x, 0);
    }
    void check_particle_world_winding(bool gpu) {
        particle_clock();
        auto *emitter = particle_world_emitter(gpu);
        attr(emitter, "scale", "-1 1 1");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), 64, 64, 255, 0, 0);
        attr(emitter, "scale", "1 1 1");
        attr(emitter, "rate", "10");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
        EXPECT_EQ(view.live, 1u);
        EXPECT_EQ(view.sequence, 1u);
        EXPECT_TRUE(view.mirrored);
    }

    struct ParticleCollisionStage {
        DomElement *emitter, *collision, *body, *collider;
    };
    void check_particle_velocity_collision(bool gpu, bool slide) {
        const char *response = slide ? "slide" : "bounce";
        auto *emitter = gpu ? particle_analytic_stage("plane", response) : particle_collision_stage(response).emitter;
        attr(emitter, "velocity", "0 0 0");
        if (slide) attr(emitter, "drag", "2");
        particle_curve(emitter, "particle-velocity-curve", "0 1", "1 -20 0 1 -20 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *runtime = scene3d_runtime(root); auto *owner = scene3d_particles(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 2));
        Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u); EXPECT_EQ(view.collisions, gpu ? 0u : 1u);
        Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.x, .1, 3e-6); EXPECT_NEAR(sample.position.y, slide ? -.949 : .101, 3e-5);
        EXPECT_NEAR(sample.velocity.x, 1, 3e-6); EXPECT_NEAR(sample.velocity.y, slide ? 0 : 20, 3e-5);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1)); scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_NEAR(sample.position.y, slide ? -.949 : 2.101, 3e-5);
        EXPECT_NEAR(sample.velocity.y, slide ? 0 : 20, 3e-5);
    }
    DomElement *particle_analytic_stage(const char *shape = "plane", const char *response = "bounce",
                                       DomElement **configuration = nullptr) {
        particle_clock();
        auto *emitter = particle_emitter();
        attr(emitter, "backend", "gpu");
        attr(emitter, "velocity", "0 -20 0");
        auto *collision = element("particle-collision", emitter);
        attr(collision, "profile", "analytic");
        attr(collision, "response", response);
        attr(collision, "radius", ".05");
        attr(collision, "restitution", "1");
        auto *volume = element(!strcmp(shape, "plane") ? "particle-plane" : "particle-sphere", collision);
        attr(volume, "offset", "-1");
        attr(volume, "center", "0 -2 0");
        attr(volume, "radius", "1");
        if (configuration) *configuration = collision;
        return emitter;
    }
    ParticleCollisionStage particle_collision_stage(const char *response = "bounce") {
        particle_clock();
        auto *floor = element("rigid-body", root);
        attr(floor, "id", "floor");
        attr(floor, "type", "fixed");
        attr(floor, "position", "0 -.5 0");
        auto *box = element("collider", floor);
        attr(box, "id", "floor-shape");
        attr(box, "shape", "box");
        attr(box, "size", "20 1 20");
        auto *emitter = particle_emitter();
        attr(emitter, "position", "0 1 0");
        attr(emitter, "velocity", "0 -20 0");
        auto *collision = element("particle-collision", emitter);
        attr(collision, "response", response);
        attr(collision, "radius", ".05");
        attr(collision, "restitution", "1");
        return {emitter, collision, floor, box};
    }
    DomElement *particle_clock(const char *timestep = ".1") {
        auto *config = element("physics", root);
        attr(config, "gravity", "0 0 0");
        attr(config, "timestep", timestep);
        attr(config, "state", "paused");
        return config;
    }
    void check_particle_noise_collision(bool gpu, bool velocity = false) {
        auto *emitter = gpu ? particle_analytic_stage() : particle_collision_stage().emitter;
        particle_noise(emitter, "2 0 0", "0");
        if (velocity) particle_curve(emitter, "particle-velocity-curve", "0 1", "1 0 0 1 0 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
        auto *owner = scene3d_particles(root);
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
        EXPECT_EQ(view.collisions, gpu ? 0u : 1u);
        Scene3dParticleSample sample, recovered;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_GT(sample.position.x, 0);
        EXPECT_NEAR(sample.velocity.x, (velocity ? 1 : 0) + .07168843746185303, 2e-6);
        EXPECT_GT(sample.velocity.y, 19.9);
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
        EXPECT_NEAR(recovered.position.x, sample.position.x, 2e-6);
        EXPECT_NEAR(recovered.velocity.x, sample.velocity.x, 2e-6);
    }
    void particle_variable_ticks(Scene3dRuntime *runtime) {
    ASSERT_TRUE(scene3d_runtime_step(runtime, 3));
    ASSERT_TRUE(scene3d_runtime_configure(runtime, .07, 8));
    ASSERT_TRUE(scene3d_runtime_step(runtime, 3));
    ASSERT_TRUE(scene3d_runtime_configure(runtime, .13, 8));
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    }
    void check_particle_variable_profile(bool velocity) {
    particle_clock();
    DomElement *emitters[2];
    for (unsigned i = 0; i < 2; i++) {
        auto *emitter = emitters[i] = particle_emitter(i ? "gpu" : "cpu");
        attr(emitter, "backend", i ? "gpu" : "cpu");
        attr(emitter, "capacity", "256"); attr(emitter, "burst", "256");
        attr(emitter, "seed", "18446744073709551614");
        attr(emitter, "drag", ".25"); attr(emitter, "gravity", "-1 -2 -3");
        if (velocity) particle_curve(emitter, "particle-velocity-curve", "0 .2 .6 1", "1 2 3 -2 -4 -6 4 8 12 0 0 0");
        else particle_noise(emitter, "2 4 8", "1024");
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *runtime = scene3d_runtime(root);
    particle_variable_ticks(runtime);
    auto *owner = scene3d_particles(root);
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitters[1], &view));
    EXPECT_EQ(view.gpu_readbacks, 0u);
    Scene3dParticleSample cpu, gpu, recovered;
    ASSERT_TRUE(scene3d_particles_sample(owner, emitters[0], 255, &cpu));
    ASSERT_TRUE(scene3d_particles_sample(owner, emitters[1], 255, &gpu));
    EXPECT_EQ(cpu.sequence, 255u); EXPECT_EQ(gpu.sequence, cpu.sequence);
    EXPECT_NEAR(gpu.position.x, cpu.position.x, 2e-4);
    EXPECT_NEAR(gpu.position.y, cpu.position.y, 2e-4);
    EXPECT_NEAR(gpu.position.z, cpu.position.z, 2e-4);
    EXPECT_NEAR(gpu.velocity.x, cpu.velocity.x, 2e-4);
    EXPECT_NEAR(gpu.velocity.y, cpu.velocity.y, 2e-4);
    EXPECT_NEAR(gpu.velocity.z, cpu.velocity.z, 2e-4);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitters[1], 255, &recovered));
    EXPECT_NEAR(recovered.position.x, gpu.position.x, 2e-4);
    EXPECT_NEAR(recovered.position.y, gpu.position.y, 2e-4);
    EXPECT_NEAR(recovered.position.z, gpu.position.z, 2e-4);
    }
    void check_particle_gpu_history(bool recycle, ParticleHistoryProfile profile) {
        DomElement *emitter;
        bool driven = profile != PARTICLE_HISTORY_ANALYTIC;
        if (driven) {
            particle_clock();
            emitter = particle_emitter();
            attr(emitter, "backend", "gpu");
            if (profile == PARTICLE_HISTORY_NOISE) particle_noise(emitter);
            else particle_curve(emitter, "particle-velocity-curve", "0 1", "1 0 0 1 0 0");
        } else
            emitter = particle_analytic_stage();
        attr(emitter, "velocity", recycle && !driven ? "0 -20 0" : "0 0 0");
        attr(emitter, "lifetime", recycle ? (driven ? ".3" : ".2") : "1000");
        if (recycle) {
            attr(emitter, "rate", driven ? "5" : "10"); attr(emitter, "capacity", "1");
            attr(emitter, "overflow", "recycle-oldest");
        }
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *owner = scene3d_particles(root);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), SCENE3D_PARTICLE_HISTORY_LIMIT + (recycle ? (driven ? 3 : 4) : 0)));
        Scene3dEmitterView before, after;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        EXPECT_EQ(before.gpu_readbacks, 0u);
        if (!recycle) {
            EXPECT_EQ(before.gpu_history_ticks, SCENE3D_PARTICLE_HISTORY_LIMIT);
            EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
            ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
            EXPECT_EQ(after.time, before.time); EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
            EXPECT_EQ(after.gpu_readbacks, 0u);
            ASSERT_NE(scene3d_particles_diagnostic(owner), nullptr);
            EXPECT_NE(strstr(scene3d_particles_diagnostic(owner), "4096"), nullptr);
        } else {
            EXPECT_LE(before.gpu_history_ticks, driven ? 3u : 2u);
            Scene3dParticleSample sample, recovered;
            ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
            scene3d_context_lost(root);
            ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
            EXPECT_EQ(recovered.sequence, sample.sequence);
            EXPECT_NEAR(recovered.position.x, sample.position.x, 2e-5);
            EXPECT_NEAR(recovered.position.y, sample.position.y, 2e-5);
            EXPECT_NEAR(recovered.position.z, sample.position.z, 2e-5);
            EXPECT_NEAR(recovered.velocity.y, sample.velocity.y, 2e-5);
        }
    }
    DomElement* runtime_stage(bool playing,const char* substeps="8",bool animate=true,DomElement** configuration=nullptr) {
        auto* config=element("physics",root);attr(config,"gravity","0 0 0");attr(config,"timestep",".01");
        attr(config,"state",playing?"playing":"paused");attr(config,"max-substeps",substeps);
        if(configuration) *configuration=config;
        auto* body=element("rigid-body",root);attr(body,"id","moving");attr(body,"type","dynamic");attr(body,"linear-velocity","1 0 0");
        auto* collider=element("collider",body);attr(collider,"id","shape");attr(collider,"shape","box");mesh("box","#ff0000","basic",body);
        if(animate) {
            auto* animated=mesh("plane","#00ff00");attr(animated,"id","animated");
            auto* clip=element("animation-clip",root);attr(clip,"id","move");attr(clip,"autoplay","true");
            auto* track=element("keyframe-track",clip);attr(track,"path","animated.position");attr(track,"type","vector");
            attr(track,"times","0 1");attr(track,"values","0 0 0 1 0 0");
        }
        return body;
    }
    struct RagdollStage {DomElement *control,*base,*tip,*config,*clip,*track;};
    RagdollStage ragdoll_stage(DomElement* parent=nullptr) {
        auto* config=element("physics",root);attr(config,"gravity","0 -10 0");attr(config,"timestep",".1");attr(config,"state","paused");
        auto* skeleton=element("skeleton",parent?parent:root);attr(skeleton,"id","rig");
        auto* base=element("bone",skeleton);attr(base,"id","base");attr(base,"position","0 2 0");attr(base,"physics-body","base-body");attr(base,"physics-offset","0 .25 0");
        auto* tip=element("bone",base);attr(tip,"id","tip");attr(tip,"position","0 1 0");attr(tip,"physics-body","tip-body");attr(tip,"physics-offset","0 .25 0");
        for(unsigned i=0;i<2;i++) {
            auto* body=element("rigid-body",root);attr(body,"id",i?"tip-body":"base-body");attr(body,"type","dynamic");attr(body,"position",i?"0 9 0":"0 8 0");
            auto* shape=element("collider",body);attr(shape,"id",i?"tip-shape":"base-shape");attr(shape,"shape","sphere");attr(shape,"radius",".1");
        }
        auto* joint=element("joint",root);attr(joint,"id","link");attr(joint,"type","distance");attr(joint,"body-a","base-body");attr(joint,"body-b","tip-body");attr(joint,"length","1");
        auto* clip=element("animation-clip",root);attr(clip,"id","walk");attr(clip,"autoplay","true");attr(clip,"duration","10");
        auto* track=element("keyframe-track",clip);attr(track,"path","base.position");attr(track,"type","vector");attr(track,"times","0 10");attr(track,"values","0 2 0 10 2 0");
        auto* control=element("ragdoll",root);attr(control,"id","person");attr(control,"bones","base tip");attr(control,"mode","animated");attr(control,"recovery-duration",".2");
        return {control,base,tip,config,clip,track};
    }
    DomElement* buffer_quad(const char* material="basic", DomElement* source=nullptr) {
        DomElement* result=source?source:mesh("buffer","#ffffff",material),*geometry=result->first_child->as_element();
        attr(geometry,"type","buffer");
        attr(geometry,"positions","-1 -1 0 1 -1 0 1 1 0 -1 1 0");attr(geometry,"indices","0 1 2 0 2 3");
        attr(geometry,"normals","0 0 1 0 0 1 0 0 1 0 0 1");return result;
    }
    DomElement* drawable(const char* tag,const char* positions,const char* color="#ff0000") {
        DomElement* result=mesh("buffer",color,"basic",nullptr,tag);attr(result->first_child->as_element(),"positions",positions);return result;
    }
    unsigned color_span(ImageSurface* image,unsigned channel,unsigned scan,bool vertical=false) {
        unsigned count=vertical?(unsigned)image->height:(unsigned)image->width,lo=count,hi=0;
        for(unsigned i=0;i<count;i++) {
            const uint8_t* pixel=(const uint8_t*)image->pixels+(vertical?i:scan)*image->pitch+(vertical?scan:i)*4;
            if(pixel[channel]) {lo=lo<i?lo:i;hi=i;}
        }
        return lo<count?hi-lo+1:0;
    }
    DomElement* map_texture(const char* id,const char* file) {
        DomElement* texture=element("texture",root);attr(texture,"id",id);attr(texture,"src",file);
        attr(texture,"min-filter","9728");attr(texture,"mag-filter","9728");return texture;
    }
    DomElement* glass_stage(DomElement** backdrop=nullptr) {
        attr(camera,"type","orthographic");attr(camera,"view_height","3");attr(root,"background","#000000");
        DomElement* background=buffer_quad(),*g=background->first_child->as_element(),*m=background->last_child->as_element();
        attr(background,"position","0 0 -1");attr(background,"scale","3 3 1");attr(g,"uvs","0 0 1 0 1 1 0 1");
        map_texture("checker","test/scene3d/assets/fidelity/colors.png");attr(m,"texture","checker");attr(m,"alpha-mode","opaque");
        DomElement* glass=buffer_quad("physical");g=glass->first_child->as_element();m=glass->last_child->as_element();
        attr(g,"uvs","0 0 1 0 1 1 0 1");attr(g,"uvs1","0 1 1 1 1 0 0 0");
        attr(glass,"position","0 0 .5");attr(glass,"rotation","0 .4 0");attr(m,"roughness",".05");attr(m,"thickness","1");
        if(backdrop) *backdrop=background;return m;
    }
    DomDocument* load_page(const char* path, float width=320, float height=240) {
        DocumentJsHostConfig host={};host.ui_context=&ui;host.resource_policy=INPUT_RESOURCE_LOCAL_ONLY;
        page=load_html_doc(doc.url,(char*)path,width,height,&host);
        if (!page) return nullptr;
        ui.document=lam::up(page);ui.viewport_width=width;ui.viewport_height=height;ui.window_width=width;ui.window_height=height;ui.create_surface(width,height);
        layout_html_doc(&ui,page,false);return page;
    }
    void pump_js() {
        for(unsigned turn=0;turn<8;turn++) {
            if(js_event_loop_virtual_clock_enabled()) js_event_loop_advance_virtual_time(1,0);
            else js_event_loop_pump_wait(1);
        }
    }
    Item run_js(const char* source) {
        Runtime* runtime=dom_document_script_runtime(page);
        if(!runtime||!radiant_eval_context_switch(runtime_get_eval_context(runtime))||
           !runtime_context_bind_retained(runtime,runtime_get_eval_context(runtime))||!radiant_bind_document_script_host(&ui,page)) return ItemError;
        RootFrame roots(1);Rooted<Item> code(roots,make_string_item(source));return js_builtin_eval(code.get());
    }
    void check_particle_overflow(bool gpu, bool sheet = false) {
        particle_clock();
        auto *dropped = particle_emitter("drop", "box");
        auto *recycled = particle_emitter("recycle", "box");
        auto *control = particle_emitter("control", "box");
        for (auto *emitter : {dropped, recycled, control}) {
            attr(emitter, "backend", gpu ? "gpu" : "cpu");
            attr(emitter, "capacity", emitter == control ? "16" : "2");
            attr(emitter, "burst", "0");
            attr(emitter, "rate", "30");
            attr(emitter, "lifetime", ".15");
            if (sheet) { auto *sheet_control = particle_sheet(emitter, "fps"); attr(sheet_control, "random-start", "true"); }
        }
        attr(recycled, "overflow", "recycle-oldest");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        auto *owner = scene3d_particles(root);
        auto *runtime = scene3d_runtime(root);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 2));
        Scene3dEmitterView drop, recycle;
        ASSERT_TRUE(scene3d_particles_view(owner, dropped, &drop));
        ASSERT_TRUE(scene3d_particles_view(owner, recycled, &recycle));
        EXPECT_EQ(drop.sequence, 6u);
        EXPECT_EQ(drop.spawned, 2u);
        EXPECT_EQ(drop.dropped, 4u);
        EXPECT_EQ(recycle.spawned, 6u);
        EXPECT_EQ(recycle.recycled, 4u);
        Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(owner, recycled, 0, &sample));
        EXPECT_EQ(sample.sequence, 4u);
        ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
        Scene3dParticleSample small, large;
        ASSERT_TRUE(scene3d_particles_sample(owner, dropped, 0, &small));
        ASSERT_TRUE(scene3d_particles_sample(owner, control, 3, &large));
        EXPECT_EQ(small.sequence, 6u);
        EXPECT_EQ(large.sequence, small.sequence);
        EXPECT_FLOAT_EQ(small.position.x, large.position.x);
        EXPECT_FLOAT_EQ(small.position.y, large.position.y);
        EXPECT_FLOAT_EQ(small.position.z, large.position.z);
        EXPECT_EQ(small.frame, large.frame);
    }
    enum ParticleTemplateFeature { TEMPLATE_WORLD = 1, TEMPLATE_SURFACE = 2, TEMPLATE_ROTATION = 4,
                                   TEMPLATE_NOISE = 8, TEMPLATE_COLOR = 16, TEMPLATE_SHEET = 32, TEMPLATE_VELOCITY = 64, TEMPLATE_BILLBOARD = 128, TEMPLATE_TRAIL = 256 };
    void check_particle_template(bool gpu, unsigned features = 0) {
        bool world = features & TEMPLATE_WORLD, surface = features & TEMPLATE_SURFACE;
        bool rotation = features & TEMPLATE_ROTATION, noise = features & TEMPLATE_NOISE;
        particle_clock();
        if (surface)
            particle_surface_geometry();
        auto *emitter = surface ? particle_surface_emitter(gpu) : particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "space", world ? "world" : "local");
        attr(emitter, "velocity", "1 0 0");
        if (rotation)
            particle_rotation_curve(emitter);
        if (noise)
            particle_noise(emitter);
        if (features & TEMPLATE_SHEET) particle_sheet(emitter, "fps");
        if (features & TEMPLATE_TRAIL) particle_trail(emitter);
        if (features & TEMPLATE_BILLBOARD) attr(emitter, "presentation", "billboard");
        if (features & TEMPLATE_VELOCITY) particle_curve(emitter, "particle-velocity-curve", "0 1", "1 0 0 1 0 0");
        if (features & TEMPLATE_COLOR) {
            particle_curve(emitter, "particle-color-curve", "0 1", "1 0 0 0 1 0");
            particle_curve(emitter, "particle-opacity-curve", "0 1", "1 0");
        }
        ASSERT_NE(snapshot(), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
        auto *owner = scene3d_particles(root);
        Scene3dEmitterView before, after;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        char diagnostic[256] = {};
        auto *replay = scene3d_particles_replay(owner, 1, .1, diagnostic, sizeof(diagnostic));
        ASSERT_NE(replay, nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        EXPECT_FALSE(scene3d_particles_adopt(owner, replay));
        scene3d_particles_destroy(replay);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        Scene3dParticleSample sample_before;
        if (features & (TEMPLATE_COLOR | TEMPLATE_SHEET | TEMPLATE_VELOCITY))
            ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample_before));
        auto *previous = root;
        create_scene_root();
        particle_clock();
        if (surface)
            particle_surface_geometry();
        emitter = surface ? particle_surface_emitter(gpu) : particle_emitter();
        attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "space", world ? "world" : "local");
        attr(emitter, "velocity", "1 0 0");
        if (rotation)
            particle_rotation_curve(emitter);
        if (noise)
            particle_noise(emitter);
        if (features & TEMPLATE_SHEET) particle_sheet(emitter, "fps");
        if (features & TEMPLATE_TRAIL) particle_trail(emitter);
        if (features & TEMPLATE_BILLBOARD) attr(emitter, "presentation", "billboard");
        if (features & TEMPLATE_VELOCITY) particle_curve(emitter, "particle-velocity-curve", "0 1", "1 0 0 1 0 0");
        if (features & TEMPLATE_COLOR) {
            particle_curve(emitter, "particle-color-curve", "0 1", "1 0 0 0 1 0");
            particle_curve(emitter, "particle-opacity-curve", "0 1", "1 0");
        }
        scene3d_follow_rebuild(&doc, previous, root);
        doc.root = lam::up(root);
        mutated();
        ASSERT_NE(snapshot(), nullptr);
        EXPECT_EQ(scene3d_particles(root), owner);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.matrices, before.matrices);
        EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
        EXPECT_EQ(after.time, before.time);
        EXPECT_EQ(after.sequence, before.sequence);
        EXPECT_EQ(after.identity, before.identity);
        if (features & TEMPLATE_BILLBOARD) EXPECT_TRUE(after.billboard);
        if (features & TEMPLATE_TRAIL) {
            EXPECT_EQ(after.trail.points, before.trail.points); EXPECT_EQ(after.trail.head, before.trail.head);
            EXPECT_EQ(after.trail.samples, before.trail.samples);
        }
        if (features & TEMPLATE_SHEET) {
            Scene3dParticleSample sample;
            ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
            EXPECT_EQ(sample.frame, 3u); EXPECT_EQ(sample.frame, sample_before.frame);
        }
        if (features & TEMPLATE_VELOCITY) {
            Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
            EXPECT_FLOAT_EQ(sample.position.x, sample_before.position.x);
            EXPECT_FLOAT_EQ(sample.velocity.x, sample_before.velocity.x);
        }
        if (features & TEMPLATE_COLOR) {
            Scene3dParticleSample sample;
            ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
            for (unsigned c = 0; c < 4; c++) EXPECT_FLOAT_EQ(sample.color[c], sample_before.color[c]);
        }
        if (rotation) {
            Scene3dParticleSample sample;
            ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
            EXPECT_NEAR(sample.rotation.x, 1.5, 2e-6);
            EXPECT_NEAR(sample.rotation.y, -3, 2e-6);
            EXPECT_NEAR(sample.rotation.z, 4.5, 2e-6);
        }
    }
    void check_particle_owner_retirement(bool surface) {
        particle_clock();
        if (surface)
            particle_surface_geometry();
        auto *emitter = surface ? particle_surface_emitter(true) : particle_emitter();
        attr(emitter, "backend", "gpu");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        char diagnostic[256] = {};
        auto *candidate = scene3d_particles_replay(scene3d_particles(root), 1, .1, diagnostic, sizeof(diagnostic));
        ASSERT_NE(candidate, nullptr);
        doc.root = nullptr;
        scene3d_collect(&doc);
        Scene3dEmitterView view;
        EXPECT_FALSE(scene3d_particles_view(candidate, emitter, &view));
        scene3d_particles_destroy(candidate);
    }

    struct ParticleBridgeCommand {
        const char *run, *check;
    };
    void check_particle_commands(const ParticleBridgeCommand *commands, unsigned count) {
        ASSERT_NE(load_page("test/scene3d/particles-cpu.html"), nullptr);
        pump_js();
        for (unsigned i = 0; i < count; i++) {
            const auto &command = commands[i];
            SCOPED_TRACE(command.run);
            ASSERT_FALSE(item_is_error(run_js(command.run)));
            pump_js();
            EXPECT_TRUE(ItemReader(run_js(command.check).to_const()).asBool());
        }
    }
    void check_particle_color_bridge(bool gpu) {
        ParticleBridgeCommand commands[] = {
            {gpu ? "configureParticleColor('gpu');particleRequest('capabilities')"
                 : "configureParticleColor('cpu');particleRequest('capabilities')",
             "particleResult.particles_color_curves===true&&particleResult.particles_opacity_curves===true&&particleResult.particles_depth_ordering===true"},
            {"particleRequest('step',2)", "particleResult.tick===2"},
            {"particleRequest('read')", "particleResult.emitters[0].live===2n&&"
                "Math.abs(particleResult.emitters[0].samples[0].color[2]-1)<1e-6&&particleResult.emitters[0].samples[0].color[3]===.5"},
            {"particleResult.emitters[0].samples[0].color[2]=999;particleRequest('read')",
             "Math.abs(particleResult.emitters[0].samples[0].color[2]-1)<1e-6"},
            {"particleRequest('seek',.2)", "particleResult.tick===2"},
            {"particleRequest('read')", "particleResult.emitters[0].live===2n&&"
                "Math.abs(particleResult.emitters[0].samples[0].color[2]-1)<1e-6&&particleResult.emitters[0].samples[1].color[0]===1"}};
        check_particle_commands(commands, sizeof(commands) / sizeof(commands[0]));
    }
    void check_particle_velocity_bridge(bool gpu) {
        ParticleBridgeCommand commands[] = {
            {gpu ? "configureParticleVelocity('gpu');particleRequest('capabilities')"
                 : "configureParticleVelocity('cpu');particleRequest('capabilities')", "particleResult.particles_velocity_curves===true"},
            {"particleRequest('step',3)", "particleResult.tick===3&&particleResult.faulted===false"},
            {"particleRequest('read')", "Math.abs(particleResult.emitters[0].samples[0].position[0]-.24)<1e-5&&Math.abs(particleResult.emitters[0].samples[0].velocity[0]-1.8)<1e-5"},
            {"particleResult.emitters[0].samples[0].velocity[0]=999;particleRequest('read')",
             "Math.abs(particleResult.emitters[0].samples[0].velocity[0]-1.8)<1e-5"},
            {"particleRequest('seek',.4)", "particleResult.tick===4"},
            {"particleRequest('read')", "Math.abs(particleResult.emitters[0].samples[0].position[0]-.42)<1e-5&&Math.abs(particleResult.emitters[0].samples[0].velocity[0]-2.2)<1e-5"}};
        check_particle_commands(commands, sizeof(commands) / sizeof(commands[0]));
    }
    void check_particle_billboard_bridge(bool gpu) {
        ParticleBridgeCommand commands[] = {
            {gpu ? "configureParticleBillboard('gpu');particleRequest('capabilities')" : "configureParticleBillboard('cpu');particleRequest('capabilities')",
             "particleResult.particles_billboards===true"},
            {"particleRequest('step',2)", "particleResult.tick===2"},
            {"particleRequest('read')", "particleResult.emitters[0].presentation==='billboard'&&Math.abs(particleResult.emitters[0].samples[0].age-.1)<1e-8"},
            {"particleResult.emitters[0].presentation='mesh';document.getElementById('main').setAttribute('position','4 0 0');particleRequest('read')",
             "particleResult.emitters[0].presentation==='billboard'&&Math.abs(particleResult.emitters[0].samples[0].age-.1)<1e-8"},
            {"document.getElementById('sparks').setAttribute('presentation','mesh');particleRequest('read')",
             "particleResult.emitters[0].presentation==='mesh'&&Math.abs(particleResult.emitters[0].samples[0].age-.1)<1e-8"},
            {"document.getElementById('sparks').setAttribute('presentation','billboard');particleRequest('seek',.3)", "particleResult.tick===3"},
            {"particleRequest('read')", "particleResult.emitters[0].presentation==='billboard'&&Math.abs(particleResult.emitters[0].samples[0].age-.2)<1e-8&&particleResult.emitters[0].samples[0].position[0]===0"}};
        check_particle_commands(commands, sizeof(commands) / sizeof(commands[0]));
    }
    void check_particle_sheet_bridge(bool gpu) {
        ParticleBridgeCommand commands[] = {
            {gpu ? "configureParticleSheet('gpu');particleRequest('capabilities')"
                 : "configureParticleSheet('cpu');particleRequest('capabilities')", "particleResult.particles_texture_sheet===true"},
            {"particleRequest('step',3)", "particleResult.tick===3"},
            {"particleRequest('read')", "particleResult.emitters[0].samples[0].frame===2&&particleResult.emitters[0].sheet_grid[0]===2&&particleResult.emitters[0].sheet_grid[1]===2"},
            {"particleResult.emitters[0].samples[0].frame=999;particleResult.emitters[0].sheet_grid[0]=99;particleRequest('read')",
             "particleResult.emitters[0].samples[0].frame===2&&particleResult.emitters[0].sheet_grid[0]===2"},
            {"particleRequest('seek',.4)", "particleResult.tick===4"},
            {"particleRequest('read')", "particleResult.emitters[0].samples[0].frame===3"}};
        check_particle_commands(commands, sizeof(commands) / sizeof(commands[0]));
    }
    void check_particle_surface_bridge(bool gpu) {
        ParticleBridgeCommand commands[] = {
            {gpu ? "configureParticleSurface('gpu');particleRequest('step',1)"
                 : "configureParticleSurface('cpu');particleRequest('step',1)",
             "particleResult.tick===1&&particleResult.faulted===false"},
            {"particleRequest('read')", "particleResult.emitters[0].surface_versions===1n&&"
                                        "particleResult.emitters[0].surface_triangles===2n&&"
                                        "particleResult.emitters[0].samples[0].velocity[2]===1"},
            {"globalThis.surfaceFirstX=particleResult.emitters[0].samples[0].position[0];"
             "moveParticleSurface();particleRequest('step',1)",
             "particleResult.tick===2"},
            {"particleRequest('read')",
             "particleResult.emitters[0].surface_versions===2n&&"
             "particleResult.emitters[0].live===2n&&"
             "Math.abs(particleResult.emitters[0].samples[0].position[0]-surfaceFirstX)<1e-6&&"
             "particleResult.emitters[0].samples[1].position[0]>9.89"},
            {"particleRequest('seek',.2)", "particleResult.tick===2"},
            {"particleRequest('read')", "particleResult.emitters[0].surface_versions===1n&&"
                                        "particleResult.emitters[0].live===3n&&"
                                        "particleResult.emitters[0].samples[0].position[0]>9.89"}};
        check_particle_commands(commands, sizeof(commands) / sizeof(commands[0]));
    }
    void check_particle_world_bridge(bool gpu) {
        ParticleBridgeCommand commands[] = {
            {gpu ? "configureParticleWorld('gpu');particleRequest('step',1)"
                 : "configureParticleWorld('cpu');particleRequest('step',1)",
             "particleResult.tick===1&&particleResult.faulted===false"},
            {"moveParticleWorld();particleRequest('step',1)", "particleResult.tick===2"},
            {"particleRequest('read')", "particleResult.emitters[0].space==='world'&&"
                                        "particleResult.emitters[0].live===2n&&"
                                        "Math.abs(particleResult.emitters[0].samples[0].position[0]+.5)<1e-5&&"
                                        "Math.abs(particleResult.emitters[0].samples[0].position[1]-.15)<1e-5"},
            {"particleRequest('seek',.2)", "particleResult.tick===2"},
            {"particleRequest('read')", "particleResult.emitters[0].live===3n&&"
                                        "Math.abs(particleResult.emitters[0].samples[0].position[0]-100.4)<1e-4"}};
        check_particle_commands(commands, sizeof(commands) / sizeof(commands[0]));
    }
    void check_particle_bridge(bool gpu) {
        ASSERT_NE(load_page("test/scene3d/particles-cpu.html"), nullptr);
        pump_js();
        if (gpu) {
            ASSERT_FALSE(item_is_error(run_js("document.getElementById('sparks').setAttribute('backend','gpu')")));
        }
        ASSERT_FALSE(item_is_error(run_js("particleRequest('step',3)")));
        pump_js();
        ASSERT_FALSE(item_is_error(run_js("particleRequest('read')")));
        pump_js();
        EXPECT_TRUE(ItemReader(run_js("String(particleResult.emitters[0].live)==='1'&&"
                                      "Math.abs(particleResult.emitters[0].samples[0].position[0]-.2)<1e-6")
                                   .to_const())
                        .asBool());
        if (gpu) {
            EXPECT_TRUE(
                ItemReader(
                    run_js("particleResult.emitters[0].backend==='gpu'&&"
                           "particleResult.emitters[0].gpu_passes>0n&&particleResult.emitters[0].gpu_readbacks>0n")
                        .to_const())
                    .asBool());
        }
        ASSERT_FALSE(
            item_is_error(run_js("particleResult.emitters[0].samples[0].position[0]=999;particleRequest('read')")));
        pump_js();
        EXPECT_TRUE(ItemReader(run_js("Math.abs(particleResult.emitters[0].samples[0].position[0]-.2)<1e-6").to_const())
                        .asBool());
        ASSERT_FALSE(item_is_error(
            run_js("document.getElementById('sparks').setAttribute('rate','10');particleRequest('step',1)")));
        pump_js();
        ASSERT_FALSE(item_is_error(run_js("particleRequest('read')")));
        pump_js();
        EXPECT_TRUE(ItemReader(run_js("String(particleResult.emitters[0].live)==='2'").to_const()).asBool());
        ASSERT_FALSE(item_is_error(run_js("particleRequest('seek',.3)")));
        pump_js();
        ASSERT_FALSE(item_is_error(run_js("particleRequest('read')")));
        pump_js();
        EXPECT_TRUE(ItemReader(run_js("String(particleResult.emitters[0].live)==='4'&&"
                                      "Math.abs(particleResult.emitters[0].samples[0].position[0]-.2)<1e-6")
                                   .to_const())
                        .asBool());
        ASSERT_FALSE(item_is_error(run_js("particleRequest('reset')")));
        pump_js();
        ASSERT_FALSE(item_is_error(run_js("particleRequest('read')")));
        pump_js();
        EXPECT_TRUE(
            ItemReader(
                run_js(
                    "String(particleResult.emitters[0].live)==='0'&&String(particleResult.emitters[0].sequence)==='0'")
                    .to_const())
                .asBool());
    }
    void check_particle_gpu_shadows(bool world) {
        auto *caster = particle_shadow_stage(true, ".3 .3 .3").emitter;
        attr(caster, "space", world ? "world" : "local"); attr(caster, "velocity", "0 4 0");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), 64, 64, 0, 0, 0);
        pixel(snapshot(), 52, 64, 218, 0, 0);
        Scene3dStats before, after;
        ASSERT_TRUE(scene3d_stats(root, &before));
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        pixel(snapshot(), 64, 64, 218, 0, 0);
        ASSERT_TRUE(scene3d_stats(root, &after));
        EXPECT_EQ(after.shadow_passes, before.shadow_passes + 1);
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), caster, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
        // a device pose may enter the camera even while the source origin remains far outside it.
        attr(caster, "seed", "0");
        attr(caster, "velocity", "-1000 0 0");
        attr(caster, "position", "100 0 .5");
        attr(caster, "cast-shadow", "false");
        ASSERT_NE(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
        pixel(snapshot(), 64, 64, 255, 0, 0);
        attr(caster, "position", "200 0 .5");
        pixel(snapshot(), 64, 64, world ? 255 : 218, 0, 0);
        ASSERT_TRUE(scene3d_stats(root, &before));
        attr(root, "frustum-culling", "false");
        ASSERT_NE(snapshot(), nullptr);
        ASSERT_TRUE(scene3d_stats(root, &after));
        EXPECT_GT(after.graphics.draws - before.graphics.draws, 2u);
    }

    ImageSurface* snapshot(float width=128,float height=128,float scale=1) {
        ImageSurface* image=scene3d_snapshot(root,&ui,width,height,scale);
        EXPECT_NE(image,nullptr)<<scene3d_diagnostic(root);return image;
    }
    void pixel(ImageSurface* image,unsigned x,unsigned y,unsigned r,unsigned g,unsigned b,unsigned a=255,unsigned tolerance=3) {
        ASSERT_NE(image,nullptr);ASSERT_LT(x,(unsigned)image->width);ASSERT_LT(y,(unsigned)image->height);
        const uint8_t* p=(const uint8_t*)image->pixels+y*image->pitch+x*4;
        const unsigned expected[]={r,g,b,a};
        for (unsigned c=0;c<4;c++) EXPECT_LE((unsigned)abs((int)p[c]-(int)expected[c]),tolerance)<<"channel "<<c<<" at "<<x<<","<<y;
    }
};

TEST_F(Scene3dTest, ParticlesSeededShapesHaveBoundedIndependentDrawsAndAuthoredReplay) {
    particle_clock();
    const char *names[] = {"point", "box", "sphere", "cone"};
    DomElement *emitters[4];
    for (unsigned i = 0; i < 4; i++) {
        auto *emitter = emitters[i] = particle_emitter(names[i], names[i]);
        attr(emitter, "capacity", "1024");
        attr(emitter, "burst", "1024");
        attr(emitter, "extent", "2 4 6");
        attr(emitter, "radius", "2");
        attr(emitter, "angle", "60");
        attr(emitter, "speed", "3");
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    auto *owner = scene3d_particles(root);
    ASSERT_NE(owner, nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    double box_x = 0, sphere_squared = 0, cone_y = 0;
    for (unsigned n = 0; n < 1024; n++) {
        for (unsigned i = 0; i < 4; i++) {
            Scene3dParticleSample sample = {};
            ASSERT_TRUE(scene3d_particles_sample(owner, emitters[i], n, &sample));
            EXPECT_EQ(sample.sequence, n);
            EXPECT_EQ(sample.age, 0);
            if (i == 0 || i == 3)
                EXPECT_FLOAT_EQ(scene3d_dot(sample.position, sample.position), 0);
            if (i == 1) {
                EXPECT_LE(fabs(sample.position.x), 1);
                EXPECT_LE(fabs(sample.position.y), 2);
                EXPECT_LE(fabs(sample.position.z), 3);
                box_x += sample.position.x;
            }
            if (i == 2) {
                double radius = scene3d_dot(sample.position, sample.position);
                EXPECT_LE(radius, 4.000001);
                sphere_squared += radius;
            }
            if (i == 3) {
                EXPECT_NEAR(scene3d_dot(sample.velocity, sample.velocity), 9, 2e-6);
                EXPECT_GE(sample.velocity.y, 1.5 - 1e-6);
                cone_y += sample.velocity.y;
            }
        }
    }
    EXPECT_NEAR(box_x / 1024, 0, .06);
    EXPECT_NEAR(sphere_squared / 1024, 2.4, .12);
    EXPECT_NEAR(cone_y / 1024, 2.25, .06);
    auto generation = scene3d_particles_generation(owner);
    char diagnostic[256] = {};
    auto *replay = scene3d_particles_replay(owner, 1, .1, diagnostic, sizeof(diagnostic));
    ASSERT_NE(replay, nullptr) << diagnostic;
    for (unsigned i = 0; i < 4; i++) {
        for (unsigned n : {0u, 1u, 511u, 1023u}) {
            Scene3dParticleSample before = {}, after = {};
            ASSERT_TRUE(scene3d_particles_sample(owner, emitters[i], n, &before));
            ASSERT_TRUE(scene3d_particles_sample(replay, emitters[i], n, &after));
            EXPECT_EQ(before.sequence, after.sequence);
            EXPECT_FLOAT_EQ(before.position.x, after.position.x);
            EXPECT_FLOAT_EQ(before.position.y, after.position.y);
            EXPECT_FLOAT_EQ(before.position.z, after.position.z);
            EXPECT_FLOAT_EQ(before.velocity.y, after.velocity.y);
        }
    }
    scene3d_particles_destroy(replay);
    EXPECT_EQ(scene3d_particles_generation(owner), generation);
}

TEST_F(Scene3dTest, ParticlesMotionLifetimeCurvesAndNearZeroDragMatchAnalyticalControls) {
    particle_clock();
    const char *drags[] = {"0", "1e-12", "2"};
    DomElement *emitters[3];
    for (unsigned i = 0; i < 3; i++) {
        auto *emitter = emitters[i] = particle_emitter(drags[i]);
        attr(emitter, "velocity", "1 2 3");
        attr(emitter, "gravity", "0 -10 0");
        attr(emitter, "drag", drags[i]);
        attr(emitter, "lifetime", "1");
        attr(emitter, "size", ".5");
        auto *curve = element("particle-size-curve", emitter);
        attr(curve, "times", "0 1");
        attr(curve, "values", "2 0");
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    auto *runtime = scene3d_runtime(root);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 3));
    for (unsigned i = 0; i < 3; i++) {
        Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitters[i], 0, &sample));
        double decay = i == 2 ? exp(-.4) : 1, travel = i == 2 ? (1 - decay) / 2 : .2;
        double gravity_travel = i == 2 ? (.2 - travel) / 2 : .02;
        EXPECT_NEAR(sample.age, .2, 1e-12);
        EXPECT_NEAR(sample.position.x, travel, 1e-7);
        EXPECT_NEAR(sample.position.y, 2 * travel - 10 * gravity_travel, 1e-7);
        EXPECT_NEAR(sample.velocity.y, 2 * decay - 10 * travel, 1e-6);
        EXPECT_NEAR(sample.size, .8, 1e-6);
    }
    ASSERT_TRUE(scene3d_runtime_step(runtime, 8));
    for (auto *emitter : emitters) {
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.live, 0u);
        EXPECT_EQ(view.count, 0u);
        EXPECT_EQ(view.sequence, 1u);
    }
}

TEST_F(Scene3dTest, ParticlesOverflowKeepsSpawnKeysIndependentOfDroppedAndRecycledStorage) {
    check_particle_overflow(false);
}
TEST_F(Scene3dTest, ParticlesGpuOverflowKeepsIndependentDeviceSlots) { check_particle_overflow(true); }

TEST_F(Scene3dTest, ParticlesCpuNoiseConstantAccelerationUsesTheSharedDragIntegral) {
    check_particle_noise_constant(false);
}
TEST_F(Scene3dTest, ParticlesCpuColorOpacityCurvesReachRenderer) { check_particle_color_opacity(false); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsFaceRotatedCamerasWithoutAdvancingMotion) { check_particle_billboard_facing(false); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsFaceRotatedCamerasWithoutAdvancingMotion) { check_particle_billboard_facing(true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsFacePerspectiveCamerasWithoutAdvancingMotion) { check_particle_billboard_facing(false, true); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsFacePerspectiveCamerasWithoutAdvancingMotion) { check_particle_billboard_facing(true, true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsKeepWorldDimensionsWithScaledCameraParents) { check_particle_billboard_affine_camera(false); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsKeepWorldDimensionsWithScaledCameraParents) { check_particle_billboard_affine_camera(true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsKeepLocalRollAndUnsignedAffineScale) { check_particle_billboard_roll_scale(false, false); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsKeepLocalRollAndUnsignedAffineScale) { check_particle_billboard_roll_scale(true, false); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsKeepFrozenWorldRollAndUnsignedAffineScale) { check_particle_billboard_roll_scale(false, true); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsKeepFrozenWorldRollAndUnsignedAffineScale) { check_particle_billboard_roll_scale(true, true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsRemainVisibleAcrossRolledNonuniformFrustumEdges) { check_particle_billboard_frustum(false); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsRemainVisibleAcrossRolledNonuniformFrustumEdges) { check_particle_billboard_frustum(true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsSwitchPausedPresentationAndReplayWithoutRestartingMotion) { check_particle_billboard_switch(false); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsSwitchPausedPresentationAndReplayWithoutRestartingMotion) { check_particle_billboard_switch(true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsInvalidateMaskedShadowsWhenTheCameraChanges) { check_particle_billboard_shadow(false); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsInvalidateMaskedShadowsWhenTheCameraChanges) { check_particle_billboard_shadow(true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsPreserveUv1AndMaterialAtlasTransforms) { check_particle_sheet_uv(false, false, true); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsPreserveUv1AndMaterialAtlasTransforms) { check_particle_sheet_uv(true, false, true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsPreserveAtlasOpacityAndDepthOrder) { check_particle_color_order(false, 8, true, true); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsPreserveAtlasOpacityAndDepthOrder) { check_particle_color_order(true, 131, true, true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsKeepMaximumStorageAndAtlasFrames) { check_particle_maximum_storage(false, true, false, true); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsKeepMaximumStorageAndAtlasFrames) { check_particle_maximum_storage(true, true, false, true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsDrawOnlyTheRolledAtlasParticleInTheSecondRow) { check_particle_billboard_last_row(false); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsDrawOnlyTheRolledAtlasParticleInTheSecondRow) { check_particle_billboard_last_row(true); }
TEST_F(Scene3dTest, ParticlesCpuBillboardsFollowEquivalentRolledTemplates) { check_particle_template(false, TEMPLATE_BILLBOARD | TEMPLATE_ROTATION | TEMPLATE_SHEET); }
TEST_F(Scene3dTest, ParticlesGpuBillboardsFollowEquivalentWorldTemplates) { check_particle_template(true, TEMPLATE_BILLBOARD | TEMPLATE_WORLD | TEMPLATE_ROTATION | TEMPLATE_SHEET); }
TEST_F(Scene3dTest, ParticlesBridgeBillboardCpuCopiesPresentationAcrossCameraChangesAndReplay) { check_particle_billboard_bridge(false); }
TEST_F(Scene3dTest, ParticlesBridgeBillboardGpuCopiesPresentationAcrossCameraChangesAndReplay) { check_particle_billboard_bridge(true); }
TEST_F(Scene3dTest, ParticlesBillboardAdmissionRejectsUnknownPresentationAndNonplanarGeometry) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "presentation", "billboard");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    auto *owner = scene3d_particles(root); auto generation = scene3d_particles_generation(owner);
    const char *bad[] = {"sprite", "camera", "none", "5", ""};
    for (const char *value : bad) {
        attr(emitter, "presentation", value); EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        EXPECT_EQ(scene3d_particles_generation(owner), generation);
    }
    attr(emitter, "presentation", "billboard"); auto *geometry = emitter->first_child->as_element(); attr(geometry, "type", "box");
    EXPECT_EQ(scene3d_snapshot(root, &ui, 128, 128, 1), nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root), "XY plane"), nullptr);
    attr(geometry, "type", "plane"); pixel(snapshot(), 64, 64, 255, 0, 0);
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_NEAR(view.time, .1, 1e-12); EXPECT_EQ(view.sequence, 1u);
}
TEST_F(Scene3dTest, SpritesKeepWorldDimensionsWithScaledCameraParents) {
    billboard_scaled_camera(); auto *marker = drawable("sprite", "0 0 0", "#ff0000");
    attr(marker, "size-mode", "world"); attr(marker, "size", "2 .5");
    auto *image = snapshot(); ASSERT_NE(image, nullptr);
    EXPECT_EQ(color_span(image, 3, 64), 64u); EXPECT_EQ(color_span(image, 3, 64, true), 16u);
}
TEST_F(Scene3dTest, ParticlesCpuVelocityOffsetsIntegrateAlongsideGravityAndDrag) { check_particle_velocity_drag(false); }
TEST_F(Scene3dTest, ParticlesGpuVelocityOffsetsIntegrateAlongsideGravityAndDrag) { check_particle_velocity_drag(true); }
TEST_F(Scene3dTest, ParticlesCpuVelocityKeysEditsRemovalAndReplayRetainDynamicMotion) { check_particle_velocity_edits(false); }
TEST_F(Scene3dTest, ParticlesGpuVelocityKeysEditsRemovalAndReplayRetainDynamicMotion) { check_particle_velocity_edits(true); }
TEST_F(Scene3dTest, ParticlesCpuVelocityOffsetsUseLocalSimulationAxes) { check_particle_velocity_world(false, false); }
TEST_F(Scene3dTest, ParticlesGpuVelocityOffsetsUseLocalSimulationAxes) { check_particle_velocity_world(true, false); }
TEST_F(Scene3dTest, ParticlesCpuVelocityOffsetsUseWorldSimulationAxes) { check_particle_velocity_world(false, true); }
TEST_F(Scene3dTest, ParticlesGpuVelocityOffsetsUseWorldSimulationAxes) { check_particle_velocity_world(true, true); }
TEST_F(Scene3dTest, ParticlesCpuVelocityOffsetsReachVisibleMeshesAndBounds) { check_particle_velocity_pixels(false); }
TEST_F(Scene3dTest, ParticlesGpuVelocityOffsetsReachVisibleMeshesAndBounds) { check_particle_velocity_pixels(true); }
TEST_F(Scene3dTest, ParticlesGpuVelocityPositiveLongRunRoundoffStaysInsideMotionBounds) { check_particle_velocity_roundoff(false); }
TEST_F(Scene3dTest, ParticlesGpuVelocityNegativeLongRunRoundoffStaysInsideMotionBounds) { check_particle_velocity_roundoff(true); }
TEST_F(Scene3dTest, ParticlesGpuNoiseLongRunRoundoffStaysInsideMotionBounds) { check_particle_velocity_roundoff(false, PARTICLE_HISTORY_NOISE); }
TEST_F(Scene3dTest, ParticlesGpuAnalyticLongRunRoundoffStaysInsideMotionBounds) { check_particle_velocity_roundoff(false, PARTICLE_HISTORY_ANALYTIC); }
TEST_F(Scene3dTest, ParticlesCpuVelocityOffsetsRetainBounceImpulses) { check_particle_velocity_collision(false, false); }
TEST_F(Scene3dTest, ParticlesGpuVelocityOffsetsRetainBounceImpulses) { check_particle_velocity_collision(true, false); }
TEST_F(Scene3dTest, ParticlesCpuVelocityOffsetsRetainSlideImpulses) { check_particle_velocity_collision(false, true); }
TEST_F(Scene3dTest, ParticlesGpuVelocityOffsetsRetainSlideImpulses) { check_particle_velocity_collision(true, true); }
TEST_F(Scene3dTest, ParticlesCpuVelocityOffsetsCombineWithNoiseAndCollision) { check_particle_noise_collision(false, true); }
TEST_F(Scene3dTest, ParticlesGpuVelocityOffsetsCombineWithNoiseAndCollision) { check_particle_noise_collision(true, true); }
TEST_F(Scene3dTest, ParticlesCpuVelocitySixteenKeysReachSecondStorageRow) { check_particle_rotation_rows(false, true); }
TEST_F(Scene3dTest, ParticlesGpuVelocitySixteenKeysReachSecondStorageRow) { check_particle_rotation_rows(true, true); }
TEST_F(Scene3dTest, ParticlesCpuVelocityOffsetsRetainMaximumStorage) { check_particle_maximum_storage(false, false, true); }
TEST_F(Scene3dTest, ParticlesGpuVelocityOffsetsRetainMaximumStorage) { check_particle_maximum_storage(true, false, true); }
TEST_F(Scene3dTest, ParticlesCpuVelocityOffsetsFollowEquivalentTemplates) { check_particle_template(false, TEMPLATE_VELOCITY); }
TEST_F(Scene3dTest, ParticlesGpuVelocityOffsetsFollowEquivalentTemplates) { check_particle_template(true, TEMPLATE_WORLD | TEMPLATE_VELOCITY); }
TEST_F(Scene3dTest, ParticlesBridgeVelocityCpuCopiesCombinedMotionAcrossReplay) { check_particle_velocity_bridge(false); }
TEST_F(Scene3dTest, ParticlesBridgeVelocityGpuCopiesCombinedMotionAcrossReplay) { check_particle_velocity_bridge(true); }
TEST_F(Scene3dTest, ParticlesGpuVelocityHistoryExhaustionPreservesCommittedMotion) { check_particle_gpu_history(false, PARTICLE_HISTORY_VELOCITY); }
TEST_F(Scene3dTest, ParticlesGpuVelocityReusedSlotsPruneHistoryAndRecoverCurrentBirths) { check_particle_gpu_history(true, PARTICLE_HISTORY_VELOCITY); }
void Scene3dTest::check_particle_spawn_bridge(bool gpu) {
    ParticleBridgeCommand commands[] = {
        {gpu ? "configureParticleSpawns('gpu');queueParticleSpawns([{op:'spawn',emitter:'sparks',count:3,depth:2,position:[3,0,0],velocity:[2,0,0]}],2)"
             : "configureParticleSpawns('cpu');queueParticleSpawns([{op:'spawn',emitter:'sparks',count:3,depth:2,position:[3,0,0],velocity:[2,0,0]}],2)",
         "particleResult.pending_commands===1n&&particleResult.tick===0"},
        {"particleBatch.commands[0].count=999;particleBatch.commands[0].position[0]=999;particleRequest('step',1)", "particleResult.tick===1"},
        {"particleRequest('read')", "particleResult.emitters[0].live===0n"},
        {"particleRequest('step',1)", "particleResult.tick===2"},
        {"particleRequest('read')", "particleResult.emitters[0].live===3n&&particleResult.emitters[0].samples[0].depth===2n&&Math.abs(particleResult.emitters[0].samples[0].position[0]-3)<1e-6"},
        {"particleRequest('step',1)", "particleResult.tick===3"},
        {"particleRequest('read')", "Math.abs(particleResult.emitters[0].samples[0].position[0]-3.3)<1e-6"}
    };
    check_particle_commands(commands, sizeof(commands) / sizeof(*commands));
}
TEST_F(Scene3dTest, ParticlesSpawnCommandsQueueCopiedRequestsBeforeBirthAtTheSelectedTick) { check_particle_spawn_bridge(false); }
TEST_F(Scene3dTest, ParticlesGpuSpawnCommandsQueueCopiedRequestsBeforeBirthAtTheSelectedTick) { check_particle_spawn_bridge(true); }
// a spawn rotation turns that birth's basis: a quarter turn about Y carries the authored +X velocity to -Z,
// while the request's added velocity stays in simulation axes; the turned birth asks for rotation-safe bounds
void Scene3dTest::check_particle_spawn_rotation(bool gpu) {
    ParticleBridgeCommand commands[] = {
        {gpu ? "configureParticleSpawns('gpu');queueParticleSpawns([{op:'spawn',emitter:'sparks',count:1,position:[3,0,0],velocity:[2,0,0],rotation:[0,Math.PI/2,0]}],2)"
             : "configureParticleSpawns('cpu');queueParticleSpawns([{op:'spawn',emitter:'sparks',count:1,position:[3,0,0],velocity:[2,0,0],rotation:[0,Math.PI/2,0]}],2)",
         "particleResult.pending_commands===1n&&particleResult.tick===0"},
        {"particleRequest('step',1)", "particleResult.tick===1"},
        {"particleRequest('step',1)", "particleResult.tick===2"},
        {"particleRequest('read')", "particleResult.emitters[0].live===1n&&Math.abs(particleResult.emitters[0].samples[0].position[0]-3)<1e-6"},
        {"particleRequest('step',1)", "particleResult.tick===3"},
        {"particleRequest('read')", "Math.abs(particleResult.emitters[0].samples[0].position[0]-3.2)<1e-5&&"
            "Math.abs(particleResult.emitters[0].samples[0].position[2]+.1)<1e-5"},
        {"particleRequest('capabilities')", "particleResult.particles_spawn_rotation===true"}
    };
    check_particle_commands(commands, sizeof(commands) / sizeof(*commands));
    auto *world = dom_find_element_by_id(page->root, "world"), *emitter = dom_find_element_by_id(page->root, "sparks");
    ASSERT_NE(world, nullptr); ASSERT_NE(emitter, nullptr);
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(scene3d_particles(world), emitter, &view));
    EXPECT_TRUE(view.rotating);
}
TEST_F(Scene3dTest, ParticlesSpawnRotationTurnsTheBirthBasis) { check_particle_spawn_rotation(false); }
TEST_F(Scene3dTest, ParticlesGpuSpawnRotationTurnsTheBirthBasis) { check_particle_spawn_rotation(true); }









TEST_F(Scene3dTest, ParticlesGpuTrailAdmitsDeviceHistoryWithoutOrdinaryReadbacks) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "backend", "gpu");
    attr(emitter, "velocity", "1 0 0"); particle_trail(emitter, "3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 6)); auto *owner = scene3d_particles(root);
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view)); EXPECT_EQ(view.gpu_readbacks, 0u);
    Scene3dParticleTrailPoint points[64]; unsigned count;
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, points, &count)); ASSERT_EQ(count, 4u);
    for (unsigned i = 0; i < count; i++) {
        EXPECT_NEAR(points[i].position.x, .5 - .1 * i, 2e-6); EXPECT_NEAR(points[i].age, .1 * i, 2e-6);
    }
}
void Scene3dTest::check_particle_trail_admits_bounded_history_without_changing_heads(bool gpu) {
    particle_clock(); auto *emitter = particle_emitter();
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    attr(emitter, "velocity", "1 0 0");
    particle_trail(emitter, "3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 6));
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), emitter, 0, &sample));
    EXPECT_NEAR(sample.position.x, .5, 1e-6); EXPECT_DOUBLE_EQ(sample.age, .5);
    Scene3dParticleTrailPoint points[64]; unsigned count = 0;
    ASSERT_TRUE(scene3d_particles_trail_samples(scene3d_particles(root), emitter, 0, points, &count));
    ASSERT_EQ(count, 4u);
    for (unsigned i = 0; i < count; i++) {
        EXPECT_NEAR(points[i].position.x, .5 - .1 * i, 1e-6);
        EXPECT_NEAR(points[i].age, .1 * i, 1e-6);
    }
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_seek(root, 6));
    ASSERT_TRUE(scene3d_particles_trail_samples(scene3d_particles(root), emitter, 0, points, &count));
    ASSERT_EQ(count, 4u); EXPECT_NEAR(points[3].position.x, .2, 1e-6);
}
TEST_F(Scene3dTest, ParticlesCpuTrailAdmitsBoundedHistoryWithoutChangingHeads) { check_particle_trail_admits_bounded_history_without_changing_heads(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailAdmitsBoundedHistoryWithoutChangingHeads) { check_particle_trail_admits_bounded_history_without_changing_heads(true); }

void Scene3dTest::check_particle_trail_renders_history_and_clips_its_time_window(bool gpu) {
    particle_clock(); attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
    auto *emitter = particle_emitter(); attr(emitter, "velocity", "2 0 0");
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    particle_curve(emitter, "particle-size-curve", "0 1", "0 0");
    auto *trail = particle_trail(emitter); attr(trail, "lifetime", ".25");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 6));
    auto *image = snapshot(); ASSERT_NE(image, nullptr);
    pixel(image, 88, 64, 255, 0, 0); pixel(image, 72, 64, 0, 0, 0, 0);
    pixel(image, 88, 58, 0, 0, 0, 0);
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
    EXPECT_EQ(view.count, 0u); EXPECT_EQ(view.live, 1u); EXPECT_EQ(view.trail.samples, 9u);
    EXPECT_EQ(view.gpu_readbacks, 0u);
    attr(trail, "lifetime", "1"); image = snapshot(); ASSERT_NE(image, nullptr);
    pixel(image, 72, 64, 255, 0, 0);
    scene3d_context_lost(root); pixel(snapshot(), 72, 64, 255, 0, 0);
}
TEST_F(Scene3dTest, ParticlesCpuTrailRendersHistoryAndClipsItsTimeWindow) { check_particle_trail_renders_history_and_clips_its_time_window(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailRendersHistoryAndClipsItsTimeWindow) { check_particle_trail_renders_history_and_clips_its_time_window(true); }

void Scene3dTest::check_particle_trail_edits_retain_heads_and_reset_only_changed_sample_counts(bool gpu) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "velocity", "1 0 0");
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    auto *trail = particle_trail(emitter, "3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 6)); auto *owner = scene3d_particles(root);
    Scene3dParticleTrailPoint before[64], after[64]; unsigned a, b;
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, before, &a));
    attr(trail, "width", "1"); attr(trail, "lifetime", ".1"); attr(trail, "fade", "true");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b));
    ASSERT_EQ(a, b); EXPECT_EQ(memcmp(before, after, a * sizeof(*before)), 0);
    attr(trail, "segments", "7"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); EXPECT_EQ(b, 0u);
    Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_NEAR(sample.position.x, .5, 1e-6); EXPECT_DOUBLE_EQ(sample.age, .5); EXPECT_EQ(sample.sequence, 0u);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); ASSERT_EQ(b, 1u);
    EXPECT_NEAR(after[0].position.x, .6, 1e-6);
}
TEST_F(Scene3dTest, ParticlesCpuTrailEditsRetainHeadsAndResetOnlyChangedSampleCounts) { check_particle_trail_edits_retain_heads_and_reset_only_changed_sample_counts(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailEditsRetainHeadsAndResetOnlyChangedSampleCounts) { check_particle_trail_edits_retain_heads_and_reset_only_changed_sample_counts(true); }
void Scene3dTest::check_particle_trail_rejected_peer_cannot_publish_candidate_history(bool gpu) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "velocity", "1 0 0"); particle_trail(emitter);
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    auto *peer = particle_emitter("peer"); attr(peer, "backend", "gpu");
    attr(peer, "velocity", "3e38 0 0"); attr(peer, "gravity", "3e38 0 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 2)); auto *owner = scene3d_particles(root);
    Scene3dParticleTrailPoint before[64], after[64]; unsigned a, b;
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, before, &a));
    auto generation = scene3d_particles_generation(owner);
    EXPECT_FALSE(scene3d_runtime_step(runtime, 1)); EXPECT_EQ(scene3d_particles_generation(owner), generation);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b));
    ASSERT_EQ(a, b); EXPECT_EQ(memcmp(before, after, a * sizeof(*before)), 0);
    attr(peer, "gravity", "0 0 0"); attr(peer, "velocity", "0 0 0"); attr(peer, "seed", "1");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    // particle phase failures fault the clock; seek repairs it through the coordinated replay path.
    ASSERT_TRUE(scene3d_seek(root, 2)); ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); ASSERT_EQ(b, 3u);
    EXPECT_NEAR(after[0].position.x, .2, 1e-6); EXPECT_NEAR(after[2].age, .2, 1e-6);
}
TEST_F(Scene3dTest, ParticlesCpuTrailRejectedPeerCannotPublishCandidateHistory) { check_particle_trail_rejected_peer_cannot_publish_candidate_history(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailRejectedPeerCannotPublishCandidateHistory) { check_particle_trail_rejected_peer_cannot_publish_candidate_history(true); }
void Scene3dTest::check_particle_trail_drops_recycle_and_expiry_respect_physical_ownership(bool gpu) {
    particle_clock(); DomElement *emitters[2];
    for (unsigned i = 0; i < 2; i++) {
        auto *emitter = emitters[i] = particle_emitter(i ? "recycle" : "drop");
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
        attr(emitter, "capacity", "1"); attr(emitter, "burst", "0"); attr(emitter, "rate", "10");
        attr(emitter, "lifetime", ".35"); attr(emitter, "velocity", "1 0 0");
        attr(emitter, "overflow", i ? "recycle-oldest" : "drop-new"); particle_trail(emitter);
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 4)); auto *owner = scene3d_particles(root);
    Scene3dParticleTrailPoint points[64]; unsigned count;
    for (unsigned i = 0; i < 2; i++) {
        ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitters[i], 0, points, &count));
        EXPECT_EQ(count, i ? 1u : 4u); EXPECT_NEAR(points[0].position.x, i ? 0 : .3, 1e-6);
    }
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitters[0], 0, points, &count));
    ASSERT_EQ(count, 1u); EXPECT_FLOAT_EQ(points[0].position.x, 0);
    for (auto *emitter : emitters) attr(emitter, "emitting", "false");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(runtime, 4));
    for (auto *emitter : emitters) EXPECT_FALSE(scene3d_particles_trail_samples(owner, emitter, 0, points, &count));
}
TEST_F(Scene3dTest, ParticlesCpuTrailDropsRecycleAndExpiryRespectPhysicalOwnership) { check_particle_trail_drops_recycle_and_expiry_respect_physical_ownership(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailDropsRecycleAndExpiryRespectPhysicalOwnership) { check_particle_trail_drops_recycle_and_expiry_respect_physical_ownership(true); }
void Scene3dTest::check_particle_trail_samples_curved_gravity_motion_and_variable_steps(bool gpu) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "velocity", "1 2 0");
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    attr(emitter, "gravity", "0 -4 0"); particle_trail(emitter);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 4));
    ASSERT_TRUE(scene3d_runtime_configure(runtime, .2, 1)); ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    Scene3dParticleTrailPoint points[64]; unsigned count;
    ASSERT_TRUE(scene3d_particles_trail_samples(scene3d_particles(root), emitter, 0, points, &count));
    ASSERT_EQ(count, 5u); const double times[] = {.5,.3,.2,.1,0};
    for (unsigned i = 0; i < count; i++) {
        EXPECT_NEAR(points[i].position.x, times[i], 1e-6);
        EXPECT_NEAR(points[i].position.y, 2 * times[i] - 2 * times[i] * times[i], 1e-6);
        EXPECT_NEAR(points[i].age, .5 - times[i], 1e-6);
    }
}
TEST_F(Scene3dTest, ParticlesCpuTrailSamplesCurvedGravityMotionAndVariableSteps) { check_particle_trail_samples_curved_gravity_motion_and_variable_steps(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailSamplesCurvedGravityMotionAndVariableSteps) { check_particle_trail_samples_curved_gravity_motion_and_variable_steps(true); }
TEST_F(Scene3dTest, ParticlesCpuTrailAdmissionRejectsInvalidDescriptionsWithoutPublishing) {
    particle_clock(); auto *emitter = particle_emitter(); auto *trail = particle_trail(emitter);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *owner = scene3d_particles(root);
    auto generation = scene3d_particles_generation(owner);
    const char *fields[] = {"segments", "segments", "segments", "segments", "width", "width", "lifetime", "lifetime", "fade"};
    const char *values[] = {"0", "64", "1.5", "nan", "0", "1000001", "-1", "1e-99", "maybe"};
    for (unsigned i = 0; i < 9; i++) {
        SCOPED_TRACE(values[i]); attr(trail, fields[i], values[i]);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr); EXPECT_EQ(scene3d_particles_generation(owner), generation);
        attr(trail, fields[i], !strcmp(fields[i], "segments") ? "8" : !strcmp(fields[i], "fade") ? "false" : ".5");
    }
    attr(emitter, "backend", "gpu"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    attr(emitter, "backend", "cpu"); particle_trail(emitter); EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
}
void Scene3dTest::check_particle_trail_padded_and_maximum_storage_reject_scene_point_overflow(bool gpu) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "capacity", "16384");
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    auto *trail = particle_trail(emitter, "63");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *owner = scene3d_particles(root);
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.trail.records * view.trail.samples, 1048576u);
    auto *peer = particle_emitter("peer"); attr(peer, "capacity", "129"); particle_trail(peer, "1");
    auto generation = scene3d_particles_generation(owner);
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr); EXPECT_EQ(scene3d_particles_generation(owner), generation);
    attr(trail, "segments", "62"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, peer, &view)); EXPECT_EQ(view.trail.records, 192u);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dParticleTrailPoint points[64]; unsigned count;
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, points, &count)); EXPECT_EQ(count, 1u);
}
TEST_F(Scene3dTest, ParticlesCpuTrailPaddedAndMaximumStorageRejectScenePointOverflow) { check_particle_trail_padded_and_maximum_storage_reject_scene_point_overflow(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailPaddedAndMaximumStorageRejectScenePointOverflow) { check_particle_trail_padded_and_maximum_storage_reject_scene_point_overflow(true); }

TEST_F(Scene3dTest, ParticlesGpuTrailLocalCentersAndWidthsFollowTheCurrentEmitterFrame) { check_particle_trail_space(false, true); }
TEST_F(Scene3dTest, ParticlesGpuTrailWorldCentersAndWidthsSurviveEmitterMovement) { check_particle_trail_space(true, true); }
TEST_F(Scene3dTest, ParticlesGpuTrailFollowsEquivalentWorldTemplatesAndCommittedStyle) { check_particle_template(true, TEMPLATE_TRAIL | TEMPLATE_WORLD | TEMPLATE_COLOR | TEMPLATE_SHEET | TEMPLATE_VELOCITY); }
TEST_F(Scene3dTest, ParticlesCpuTrailLocalCentersAndWidthsFollowTheCurrentEmitterFrame) { check_particle_trail_space(false); }
TEST_F(Scene3dTest, ParticlesCpuTrailWorldCentersAndWidthsSurviveEmitterMovement) { check_particle_trail_space(true); }
TEST_F(Scene3dTest, ParticlesCpuTrailFollowsEquivalentWorldTemplatesAndCommittedStyle) { check_particle_template(false, TEMPLATE_TRAIL | TEMPLATE_WORLD | TEMPLATE_COLOR | TEMPLATE_SHEET | TEMPLATE_VELOCITY); }
void Scene3dTest::check_particle_trail_fade_uses_sample_ages_and_keeps_the_head_color(bool gpu) {
    particle_clock(); attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
    attr(root, "background", "#000000"); auto *emitter = particle_emitter(); attr(emitter, "velocity", "2 0 0");
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    particle_curve(emitter, "particle-size-curve", "0 1", "0 0");
    auto *trail = particle_trail(emitter); attr(trail, "fade", "true"); attr(trail, "lifetime", "1");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 6));
    auto *image = snapshot(); ASSERT_NE(image, nullptr);
    // sample at x=.5: relative age .25, linear red .75, then display sRGB conversion.
    pixel(image, 80, 64, 225, 0, 0, 255, 4);
    attr(trail, "fade", "false"); pixel(snapshot(), 80, 64, 255, 0, 0);
}
TEST_F(Scene3dTest, ParticlesCpuTrailFadeUsesSampleAgesAndKeepsTheHeadColor) { check_particle_trail_fade_uses_sample_ages_and_keeps_the_head_color(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailFadeUsesSampleAgesAndKeepsTheHeadColor) { check_particle_trail_fade_uses_sample_ages_and_keeps_the_head_color(true); }
void Scene3dTest::check_particle_trail_atlas_and_color_curves_use_committed_head_style(bool gpu) {
    particle_clock(); attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
    auto *emitter = particle_emitter(); auto assets = particle_sheet_assets(emitter);
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    attr(assets.sheet, "fps", "0"); attr(assets.sheet, "first", "3"); attr(assets.sheet, "count", "1");
    attr(assets.material, "uv-set", "1"); attr(emitter, "velocity", "2 0 0");
    particle_curve(emitter, "particle-size-curve", "0 1", "0 0");
    auto *color = particle_curve(emitter, "particle-color-curve", "0 1", "0 0 1 0 0 1"); particle_trail(emitter);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 6));
    pixel(snapshot(), 80, 64, 0, 0, 255);
    attr(color, "values", "0 1 0 0 1 0"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    pixel(snapshot(), 80, 64, 0, 0, 255);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1)); pixel(snapshot(), 80, 64, 0, 255, 0);
    scene3d_context_lost(root); pixel(snapshot(), 80, 64, 0, 255, 0);
}
TEST_F(Scene3dTest, ParticlesCpuTrailAtlasAndColorCurvesUseCommittedHeadStyle) { check_particle_trail_atlas_and_color_curves_use_committed_head_style(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailAtlasAndColorCurvesUseCommittedHeadStyle) { check_particle_trail_atlas_and_color_curves_use_committed_head_style(true); }
void Scene3dTest::check_particle_trail_retains_historical_centers_outside_the_head_frustum(bool gpu) {
    particle_clock(); attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
    auto *emitter = particle_emitter(); attr(emitter, "velocity", "10 0 0");
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    particle_curve(emitter, "particle-size-curve", "0 1", "0 0"); auto *trail = particle_trail(emitter);
    attr(trail, "lifetime", "1");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 6));
    pixel(snapshot(), 96, 64, 255, 0, 0);
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
    EXPECT_LE(view.trail.lo.x, 0); EXPECT_GE(view.trail.hi.x, 5);
}
TEST_F(Scene3dTest, ParticlesCpuTrailRetainsHistoricalCentersOutsideTheHeadFrustum) { check_particle_trail_retains_historical_centers_outside_the_head_frustum(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailRetainsHistoricalCentersOutsideTheHeadFrustum) { check_particle_trail_retains_historical_centers_outside_the_head_frustum(true); }
void Scene3dTest::check_particle_trail_maximum_live_storage_renders_and_recovers_last_physical_slot(bool gpu) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "capacity", "16384");
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    attr(emitter, "burst", "0"); attr(emitter, "rate", "40960"); particle_trail(emitter, "63");
    particle_curve(emitter, "particle-size-curve", "0 1", "0 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 4));
    auto *owner = scene3d_particles(root); Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view)); EXPECT_EQ(view.live, 16384u);
    Scene3dParticleTrailPoint points[64]; unsigned count;
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 16383, points, &count)); EXPECT_EQ(count, 1u);
    ASSERT_NE(snapshot(), nullptr); scene3d_context_lost(root); ASSERT_NE(snapshot(), nullptr);
}
TEST_F(Scene3dTest, ParticlesCpuTrailMaximumLiveStorageRendersAndRecoversLastPhysicalSlot) { check_particle_trail_maximum_live_storage_renders_and_recovers_last_physical_slot(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailMaximumLiveStorageRendersAndRecoversLastPhysicalSlot) { check_particle_trail_maximum_live_storage_renders_and_recovers_last_physical_slot(true); }
void Scene3dTest::check_particle_trail_second_texture_row_uses_physical_slots_and_transparent_order(bool gpu) {
    particle_clock(); attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
    auto *emitter = particle_emitter(); attr(emitter, "capacity", "130"); attr(emitter, "burst", "0");
    attr(emitter, "backend", gpu ? "gpu" : "cpu");
    attr(emitter, "rate", "10"); attr(emitter, "lifetime", "20"); attr(emitter, "velocity", "1 0 0");
    particle_curve(emitter, "particle-size-curve", "0 1", "0 0");
    particle_curve(emitter, "particle-opacity-curve", "0 .005 .01 1", "1 1 0 0"); particle_trail(emitter, "3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 131));
    auto *image = snapshot(); ASSERT_NE(image, nullptr); pixel(image, 66, 64, 255, 0, 0);
    Scene3dStats stats; ASSERT_TRUE(scene3d_stats(root, &stats)); EXPECT_GT(stats.particle_sort_passes, 0u);
    Scene3dParticleTrailPoint points[64]; unsigned count;
    ASSERT_TRUE(scene3d_particles_trail_samples(scene3d_particles(root), emitter, 129, points, &count));
    ASSERT_EQ(count, 2u); EXPECT_NEAR(points[0].position.x, .1, 1e-6); EXPECT_NEAR(points[1].position.x, 0, 1e-6);
    scene3d_context_lost(root); pixel(snapshot(), 66, 64, 255, 0, 0);
}
TEST_F(Scene3dTest, ParticlesCpuTrailSecondTextureRowUsesPhysicalSlotsAndTransparentOrder) { check_particle_trail_second_texture_row_uses_physical_slots_and_transparent_order(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailSecondTextureRowUsesPhysicalSlotsAndTransparentOrder) { check_particle_trail_second_texture_row_uses_physical_slots_and_transparent_order(true); }
TEST_F(Scene3dTest, ParticlesCpuTrailFollowsCollisionResolvedPositions) {
    auto stage = particle_collision_stage("bounce"); particle_trail(stage.emitter);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
    Scene3dParticleTrailPoint points[64]; unsigned count;
    ASSERT_TRUE(scene3d_particles_trail_samples(scene3d_particles(root), stage.emitter, 0, points, &count));
    ASSERT_EQ(count, 3u); EXPECT_NEAR(points[0].position.y, 2.101, 3e-5);
    EXPECT_NEAR(points[1].position.y, .101, 3e-5); EXPECT_NEAR(points[2].position.y, 0, 1e-6);
}
void Scene3dTest::check_particle_trail_bridge(bool gpu) {
    ASSERT_NE(load_page("test/scene3d/particles-cpu.html"), nullptr);
    ASSERT_FALSE(item_is_error(run_js(gpu ? "configureParticleTrail('gpu');particleRequest('step',6)" : "configureParticleTrail('cpu');particleRequest('step',6)"))); pump_js();
    ASSERT_FALSE(item_is_error(run_js("readParticleTrail()"))); pump_js();
    EXPECT_TRUE(ItemReader(run_js("particleTrail.samples.length===4&&Math.abs(particleTrail.samples[0].position[0]-.5)<1e-6&&Math.abs(particleTrail.samples[3].age-.3)<1e-6").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("particleTrail.samples[0].position[0]=999;particleTrail.samples.length=0;readParticleTrail()"))); pump_js();
    EXPECT_TRUE(ItemReader(run_js("particleTrail.samples.length===4&&Math.abs(particleTrail.samples[0].position[0]-.5)<1e-6").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("particleRequest('seek',.6)"))); pump_js();
    ASSERT_FALSE(item_is_error(run_js("readParticleTrail()"))); pump_js();
    EXPECT_TRUE(ItemReader(run_js("particleTrail.sequence===0n&&particleTrail.segments===3n&&Math.abs(particleTrail.samples[0].position[0]-.5)<1e-6").to_const()).asBool());
}
TEST_F(Scene3dTest, ParticlesBridgeCpuTrailCopiesBoundedHistoryAcrossReplay) { check_particle_trail_bridge(false); }
TEST_F(Scene3dTest, ParticlesBridgeGpuTrailCopiesBoundedHistoryAcrossReplay) { check_particle_trail_bridge(true); }

TEST_F(Scene3dTest, ParticlesGpuTrailAnalyticalHistoryStaysBoundedBeyondTheMotionJournalLimit) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "backend", "gpu");
    attr(emitter, "lifetime", "1000"); attr(emitter, "velocity", "1 0 0"); particle_trail(emitter, "3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, SCENE3D_PARTICLE_HISTORY_LIMIT + 12));
    auto *owner = scene3d_particles(root); Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view)); EXPECT_EQ(view.gpu_readbacks, 0u);
    EXPECT_EQ(view.gpu_history_ticks, 4u); EXPECT_EQ(view.trail.points, nullptr); EXPECT_EQ(view.trail.styles, nullptr);
    Scene3dParticleTrailPoint before[64], after[64]; unsigned a, b;
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, before, &a)); ASSERT_EQ(a, 4u);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); ASSERT_EQ(a, b);
    for (unsigned i = 0; i < a; i++) {
        EXPECT_NEAR(before[i].position.x, 410.7 - .1 * i, 4e-5);
        EXPECT_NEAR(after[i].position.x, before[i].position.x, 4e-5);
        EXPECT_NEAR(after[i].age, before[i].age, 1e-6);
    }
}
void Scene3dTest::check_particle_trail_checkpoint(bool stateful) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "backend", "gpu");
    attr(emitter, "velocity", "1 0 0"); auto *trail = particle_trail(emitter);
    if (stateful) particle_noise(emitter, "1e-30 0 0", "0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 5)); auto *owner = scene3d_particles(root);
    Scene3dParticleTrailPoint before[64], after[64]; unsigned a, b;
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, before, &a)); ASSERT_EQ(a, 5u);
    attr(emitter, "gravity", "0 2 0"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); ASSERT_EQ(a, b);
    EXPECT_EQ(memcmp(before, after, a * sizeof(*before)), 0);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 2));
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, before, &a));
    ASSERT_EQ(a, 7u); EXPECT_NEAR(before[0].position.x, .6, 2e-6); EXPECT_NEAR(before[0].position.y, .04, 2e-6);
    EXPECT_NEAR(before[2].position.y, 0, 1e-6);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); ASSERT_EQ(a, b);
    for (unsigned i = 0; i < a; i++) {
        EXPECT_NEAR(after[i].position.x, before[i].position.x, 2e-6);
        EXPECT_NEAR(after[i].position.y, before[i].position.y, 2e-6); EXPECT_NEAR(after[i].age, before[i].age, 1e-6);
    }
    attr(trail, "segments", "3"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); EXPECT_EQ(b, 0u);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); EXPECT_EQ(b, 1u);
    EXPECT_NEAR(after[0].position.y, .09, 2e-6);
}
TEST_F(Scene3dTest, ParticlesGpuTrailMotionCheckpointsRetainAnchoredPastAndReconstructFutureSamples) { check_particle_trail_checkpoint(false); }
TEST_F(Scene3dTest, ParticlesGpuTrailStatefulMotionCheckpointsRetainPastAndReconstructFuture) { check_particle_trail_checkpoint(true); }
TEST_F(Scene3dTest, ParticlesGpuTrailStatefulNoiseUsesTheActualTickPartitionAcrossRecovery) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "backend", "gpu");
    attr(emitter, "lifetime", "1000"); particle_noise(emitter); particle_trail(emitter, "3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 4)); ASSERT_TRUE(scene3d_runtime_configure(runtime, .125, 1));
    ASSERT_TRUE(scene3d_runtime_step(runtime, 5)); auto *owner = scene3d_particles(root);
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.gpu_readbacks, 0u); EXPECT_EQ(view.gpu_history_ticks, 9u);
    Scene3dParticleTrailPoint before[64], after[64]; unsigned a, b;
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, before, &a)); ASSERT_EQ(a, 4u);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); ASSERT_EQ(a, b);
    for (unsigned i = 0; i < a; i++) {
        EXPECT_NEAR(after[i].position.x, before[i].position.x, 2e-5);
        EXPECT_NEAR(after[i].position.y, before[i].position.y, 2e-5);
        EXPECT_NEAR(after[i].position.z, before[i].position.z, 2e-5); EXPECT_NEAR(after[i].age, i * .125, 1e-6);
    }
}
TEST_F(Scene3dTest, ParticlesGpuTrailFollowsAnalyticCollisionResolvedDevicePositions) {
    auto *emitter = particle_analytic_stage(); particle_trail(emitter);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
    Scene3dParticleTrailPoint before[64], after[64]; unsigned a, b;
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, before, &a)); ASSERT_EQ(a, 3u);
    EXPECT_NEAR(before[0].position.y, 2.101, 3e-5); EXPECT_NEAR(before[1].position.y, .101, 3e-5);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); ASSERT_EQ(a, b);
    for (unsigned i = 0; i < a; i++) EXPECT_NEAR(after[i].position.y, before[i].position.y, 3e-5);
}

TEST_F(Scene3dTest, ParticlesGpuTrailMaximumRingMatchesCpuAcrossUnequalTextureRowsAndRecovery) {
    particle_clock(); DomElement *emitters[2];
    for (unsigned i = 0; i < 2; i++) {
        auto *emitter = emitters[i] = particle_emitter(i ? "device" : "reference", "box");
        attr(emitter, "backend", i ? "gpu" : "cpu"); attr(emitter, "capacity", "65");
        attr(emitter, "burst", "65"); attr(emitter, "lifetime", "100"); attr(emitter, "velocity", "1 2 -3");
        attr(emitter, "gravity", "0 -4 0"); particle_trail(emitter, "63");
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 130));
    auto *owner = scene3d_particles(root); Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitters[1], &view)); EXPECT_EQ(view.gpu_readbacks, 0u);
    EXPECT_EQ(view.trail.columns, 64u); EXPECT_EQ(view.trail.rows, 2u); EXPECT_EQ(view.gpu_history_ticks, 64u);
    for (unsigned index : {0u,63u,64u}) {
        Scene3dParticleTrailPoint cpu[64], gpu[64], recovered[64]; unsigned a, b, c;
        ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitters[0], index, cpu, &a));
        ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitters[1], index, gpu, &b)); ASSERT_EQ(a, 64u); ASSERT_EQ(a, b);
        scene3d_context_lost(root);
        ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitters[1], index, recovered, &c)); ASSERT_EQ(c, a);
        for (unsigned j = 0; j < a; j++) {
            EXPECT_NEAR(gpu[j].position.x, cpu[j].position.x, 3e-5);
            EXPECT_NEAR(gpu[j].position.y, cpu[j].position.y, .0003);
            EXPECT_NEAR(gpu[j].position.z, cpu[j].position.z, 8e-5);
            EXPECT_NEAR(recovered[j].position.y, gpu[j].position.y, .0003);
            EXPECT_NEAR(recovered[j].age, gpu[j].age, 2e-6);
        }
    }
}
TEST_F(Scene3dTest, ParticlesGpuTrailStatefulHistoryExhaustionPreservesCommittedPointsAndRecovers) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "backend", "gpu");
    attr(emitter, "lifetime", "1000"); attr(emitter, "velocity", "1 0 0");
    particle_noise(emitter, "1e-30 0 0", "0"); particle_trail(emitter, "3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, SCENE3D_PARTICLE_HISTORY_LIMIT));
    auto *owner = scene3d_particles(root); Scene3dParticleTrailPoint before[64], after[64]; unsigned a, b;
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, before, &a)); ASSERT_EQ(a, 4u);
    auto generation = scene3d_particles_generation(owner);
    EXPECT_FALSE(scene3d_runtime_step(runtime, 1)); EXPECT_EQ(scene3d_particles_generation(owner), generation);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); ASSERT_EQ(a, b);
    EXPECT_EQ(memcmp(before, after, a * sizeof(*before)), 0);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, after, &b)); ASSERT_EQ(a, b);
    for (unsigned i = 0; i < a; i++) { EXPECT_FLOAT_EQ(before[i].position.x, after[i].position.x); EXPECT_FLOAT_EQ(before[i].age, after[i].age); }
}
TEST_F(Scene3dTest, ParticlesGpuTrailAttachesAndRemovesFromLiveMotionWithoutResettingHeads) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "backend", "gpu");
    attr(emitter, "velocity", "1 0 0"); particle_noise(emitter, "1e-30 0 0", "0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 4)); auto *owner = scene3d_particles(root);
    auto *trail = particle_trail(emitter, "3"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    Scene3dParticleTrailPoint points[64]; unsigned count;
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, points, &count)); EXPECT_EQ(count, 0u);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 4));
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, points, &count)); ASSERT_EQ(count, 4u);
    EXPECT_NEAR(points[0].position.x, .7, 2e-6); EXPECT_NEAR(points[3].position.x, .4, 2e-6);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_trail_samples(owner, emitter, 0, points, &count)); EXPECT_EQ(count, 4u);
    ASSERT_TRUE(emitter->remove_child(trail)); doc.advance_mutation_epoch();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); scene3d_context_lost(root);
    Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_NEAR(sample.position.x, .7, 2e-6); EXPECT_EQ(sample.sequence, 0u);
    EXPECT_FALSE(scene3d_particles_trail_samples(owner, emitter, 0, points, &count));
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1)); ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_NEAR(sample.position.x, .8, 2e-6);
}

TEST_F(Scene3dTest, ParticlesVelocityAdmissionRejectsMalformedAndDuplicateCurves) {
    particle_clock(); auto *emitter = particle_emitter();
    auto *curve = particle_curve(emitter, "particle-velocity-curve", "0 1", "1 2 3 -1 -2 -3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root); auto generation = scene3d_particles_generation(owner);
    const char *invalid[] = {"1 2", "nan 0 0 0 0 0", "1000001 0 0 0 0 0", "-1000001 0 0 0 0 0"};
    for (const char *values : invalid) {
        SCOPED_TRACE(values); attr(curve, "values", values);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr); EXPECT_EQ(scene3d_particles_generation(owner), generation);
    }
    attr(curve, "values", "1 2 3 -1 -2 -3"); attr(curve, "times", "0 0");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    attr(curve, "times", "0 1");
    particle_curve(emitter, "particle-velocity-curve", "0 1", "0 0 0 0 0 0");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr); EXPECT_EQ(scene3d_particles_generation(owner), generation);
}
TEST_F(Scene3dTest, ParticlesCpuVelocityOffsetsPreserveLegacySubFloatLifetimes) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "lifetime", "1e-300");
    particle_curve(emitter, "particle-velocity-curve", "0 1", "1 2 3 -1 -2 -3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1)); Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), emitter, 0, &sample));
    EXPECT_FLOAT_EQ(sample.velocity.x, 1); EXPECT_FLOAT_EQ(sample.velocity.y, 2); EXPECT_FLOAT_EQ(sample.velocity.z, 3);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1)); Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view)); EXPECT_EQ(view.live, 0u);
}
TEST_F(Scene3dTest, ParticlesGpuVelocityChangingOffsetsStayInsideReflectedMotionBounds) {
    auto *emitter = particle_analytic_stage(); attr(emitter, "velocity", "0 0 0");
    particle_curve(emitter, "particle-velocity-curve", "0 .2 .6 1", "10 -20 0 -10 20 0 20 -20 0 -20 20 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root); Scene3dParticleSample sample;
    for (unsigned i = 0; i < 16; i++) {
        Scene3dEmitterView before, after; ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after)); EXPECT_EQ(after.gpu_readbacks, before.gpu_readbacks);
        ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
        EXPECT_LE(after.lo.x, sample.position.x); EXPECT_GE(after.hi.x, sample.position.x);
        EXPECT_LE(after.lo.y, sample.position.y); EXPECT_GE(after.hi.y, sample.position.y);
    }
    scene3d_context_lost(root); Scene3dParticleSample recovered;
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
    EXPECT_NEAR(recovered.position.x, sample.position.x, 3e-5);
    EXPECT_NEAR(recovered.position.y, sample.position.y, 3e-5);
    EXPECT_NEAR(recovered.velocity.y, sample.velocity.y, 3e-5);
}
TEST_F(Scene3dTest, ParticlesGpuVelocityRejectedPeerStagesKeepCommittedCurvesAndDynamicMotion) {
    particle_clock(); auto *emitter = particle_emitter(); attr(emitter, "backend", "gpu");
    auto *curve = particle_curve(emitter, "particle-velocity-curve", "0 1", "0 0 0 4 0 0");
    auto *peer = particle_emitter("peer"); attr(peer, "backend", "gpu");
    attr(peer, "velocity", "3e38 0 0"); attr(peer, "gravity", "3e38 0 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 2));
    auto *owner = scene3d_particles(root); Scene3dEmitterView before, after;
    attr(curve, "values", "4 0 0 4 0 0"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
    EXPECT_FALSE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
    EXPECT_EQ(before.time, after.time); EXPECT_EQ(before.gpu_history_ticks, after.gpu_history_ticks);
    EXPECT_EQ(after.gpu_readbacks, before.gpu_readbacks);
    scene3d_context_lost(root); Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_NEAR(sample.position.x, 0, 3e-6); EXPECT_NEAR(sample.velocity.x, .2, 3e-6);
}
TEST_F(Scene3dTest, ParticlesCpuSheetFramesReachTheAtlasRenderer) { check_particle_sheet_pixels(false); }
TEST_F(Scene3dTest, ParticlesGpuSheetFramesReachTheAtlasRenderer) { check_particle_sheet_pixels(true); }
TEST_F(Scene3dTest, ParticlesCpuSheetModesKeysEditsAndReplayPreserveMotion) { check_particle_sheet_numeric(false); }
TEST_F(Scene3dTest, ParticlesGpuSheetModesKeysEditsAndReplayPreserveMotion) { check_particle_sheet_numeric(true); }
TEST_F(Scene3dTest, ParticlesCpuSheetMaximumCellSurvivesSecondRowAndRecovery) { check_particle_sheet_rows(false); }
TEST_F(Scene3dTest, ParticlesGpuSheetMaximumCellSurvivesSecondRowAndRecovery) { check_particle_sheet_rows(true); }
TEST_F(Scene3dTest, ParticlesCpuSheetFrameChangesInvalidateMaskedShadows) { check_particle_sheet_shadow(false); }
TEST_F(Scene3dTest, ParticlesGpuSheetFrameChangesInvalidateMaskedShadows) { check_particle_sheet_shadow(true); }
TEST_F(Scene3dTest, ParticlesCpuSheetWorldFramesKeepTheirAffineBirths) { check_particle_sheet_world(false); }
TEST_F(Scene3dTest, ParticlesGpuSheetWorldFramesKeepTheirAffineBirths) { check_particle_sheet_world(true); }
TEST_F(Scene3dTest, ParticlesCpuSheetFramesFollowTransparentDepthOrder) { check_particle_color_order(false, 8, true); }
TEST_F(Scene3dTest, ParticlesGpuSheetFramesFollowTransparentDepthOrder) { check_particle_color_order(true, 131, true); }
TEST_F(Scene3dTest, ParticlesCpuSheetKeysRemainIndependentOfDroppedStorage) { check_particle_overflow(false, true); }
TEST_F(Scene3dTest, ParticlesGpuSheetKeysRemainIndependentOfDroppedStorage) { check_particle_overflow(true, true); }
TEST_F(Scene3dTest, ParticlesCpuSheetFramesFollowEquivalentTemplates) { check_particle_template(false, TEMPLATE_SHEET); }
TEST_F(Scene3dTest, ParticlesGpuSheetFramesFollowEquivalentTemplates) { check_particle_template(true, TEMPLATE_WORLD | TEMPLATE_SHEET); }
TEST_F(Scene3dTest, ParticlesCpuSheetUsesUv1AndMapsAfterMaterialTransforms) { check_particle_sheet_uv(false, false); }
TEST_F(Scene3dTest, ParticlesGpuSheetUsesUv1AndMapsAfterMaterialTransforms) { check_particle_sheet_uv(true, false); }
TEST_F(Scene3dTest, ParticlesCpuSheetInsetControlsLinearFilteringBleed) { check_particle_sheet_uv(false, true); }
TEST_F(Scene3dTest, ParticlesGpuSheetInsetControlsLinearFilteringBleed) { check_particle_sheet_uv(true, true); }
TEST_F(Scene3dTest, ParticlesCpuSheetMaximumCapacityRetainsFrameStorage) { check_particle_maximum_storage(false, true); }
TEST_F(Scene3dTest, ParticlesGpuSheetMaximumCapacityRetainsFrameStorage) { check_particle_maximum_storage(true, true); }
TEST_F(Scene3dTest, ParticlesBridgeSheetCpuCopiesFrameAndGridAcrossReplay) { check_particle_sheet_bridge(false); }
TEST_F(Scene3dTest, ParticlesBridgeSheetGpuCopiesFrameAndGridAcrossReplay) { check_particle_sheet_bridge(true); }
TEST_F(Scene3dTest, ParticlesSheetAdmissionRejectsRangesModesAndRetainedLifetimeOverflow) {
    particle_clock();
    auto *emitter = particle_emitter(); attr(emitter, "backend", "gpu"); attr(emitter, "lifetime", "1000000");
    auto *sheet = particle_sheet(emitter, "fps");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    auto *owner = scene3d_particles(root); Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
    const char *keys[] = {"columns", "rows", "columns", "first", "count", "count", "fps", "mode", "inset", "inset", "random-start"};
    const char *bad[] = {"0", "257", "1.5", "4", "0", "5", "-1", "pingpong", ".5", "nan", "maybe"};
    const char *valid[] = {"2", "2", "2", "0", "4", "4", "10", "fps", "0", "0", "false"};
    for (unsigned i = 0; i < 11; i++) {
        attr(sheet, keys[i], bad[i]); EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.time, before.time); EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
        EXPECT_EQ(after.gpu_readbacks, 0u); attr(sheet, keys[i], valid[i]);
    }
    attr(sheet, "cycles", "1"); EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(sheet->remove_attribute("cycles")); doc.advance_mutation_epoch();
    auto *duplicate = particle_sheet(emitter); EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(emitter->remove_child(duplicate)); doc.advance_mutation_epoch();
    attr(emitter, "lifetime", "1"); attr(sheet, "fps", "1024");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr); // old births still own the long lifetime
    attr(sheet, "fps", "10"); ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after)); EXPECT_EQ(after.gpu_readbacks, 0u);
    ASSERT_TRUE(emitter->remove_child(sheet)); doc.advance_mutation_epoch();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after)); EXPECT_EQ(after.sheet_columns, 1u);
}
TEST_F(Scene3dTest, ParticlesCpuSheetPhaseAdmissionPreservesLegacySubFloatLifetimes) {
    particle_clock();
    auto *emitter = particle_emitter(); attr(emitter, "lifetime", "1e-300");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), emitter, 0, &sample)); EXPECT_EQ(sample.frame, 0u);
    particle_sheet(emitter);
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr); // advancing lifetime frames require a positive float phase domain
}
TEST_F(Scene3dTest, ParticlesGpuColorOpacityCurvesReachRenderer) { check_particle_color_opacity(true); }
TEST_F(Scene3dTest, ParticlesCpuColorValuesRetainMotionAcrossEditsRecoveryAndSeek) { check_particle_color_values(false); }
TEST_F(Scene3dTest, ParticlesGpuColorValuesRetainMotionAcrossEditsRecoveryAndSeek) { check_particle_color_values(true); }
TEST_F(Scene3dTest, ParticlesCpuColorAlphaSortsByDepthAcrossCameraChangesAndRecovery) { check_particle_color_order(false); }
TEST_F(Scene3dTest, ParticlesGpuColorAlphaSortsByDepthAcrossCameraChangesAndRecovery) { check_particle_color_order(true); }
TEST_F(Scene3dTest, ParticlesCpuColorAlphaOrderingPadsIncompleteRows) { check_particle_color_order(false, 131); }
TEST_F(Scene3dTest, ParticlesGpuColorAlphaOrderingPadsIncompleteRows) { check_particle_color_order(true, 131); }
TEST_F(Scene3dTest, ParticlesCpuColorOpaqueMaterialIgnoresCurveAlpha) { check_particle_color_material(false, "opaque", nullptr, true); }
TEST_F(Scene3dTest, ParticlesGpuColorOpaqueMaterialIgnoresCurveAlpha) { check_particle_color_material(true, "opaque", nullptr, true); }
TEST_F(Scene3dTest, ParticlesCpuColorMaskMaterialDiscardsLowCurveAlpha) { check_particle_color_material(false, "mask", ".6", false); }
TEST_F(Scene3dTest, ParticlesGpuColorMaskMaterialDiscardsLowCurveAlpha) { check_particle_color_material(true, "mask", ".6", false); }
TEST_F(Scene3dTest, ParticlesCpuColorMaskMaterialKeepsHighCurveAlphaOpaque) { check_particle_color_material(false, "mask", ".4", true); }
TEST_F(Scene3dTest, ParticlesGpuColorMaskMaterialKeepsHighCurveAlphaOpaque) { check_particle_color_material(true, "mask", ".4", true); }
TEST_F(Scene3dTest, ParticlesCpuColorOpacityFollowsEquivalentTemplates) { check_particle_template(false, TEMPLATE_COLOR); }
TEST_F(Scene3dTest, ParticlesGpuColorOpacityFollowsEquivalentTemplates) { check_particle_template(true, TEMPLATE_WORLD | TEMPLATE_COLOR); }
TEST_F(Scene3dTest, ParticlesCpuColorAlphaChangesInvalidateMaskedShadowCoverage) { check_particle_rotation_shadows(false, true); }
TEST_F(Scene3dTest, ParticlesGpuColorAlphaChangesInvalidateMaskedShadowCoverage) { check_particle_rotation_shadows(true, true); }
TEST_F(Scene3dTest, ParticlesBridgeColorCpuCopiesRgbaAcrossReplay) { check_particle_color_bridge(false); }
TEST_F(Scene3dTest, ParticlesBridgeColorGpuCopiesRgbaAcrossReplay) { check_particle_color_bridge(true); }
TEST_F(Scene3dTest, ParticlesColorAdmissionKeepsLiveStateOnMalformedDuplicateOrOutOfRangeCurves) {
    particle_clock();
    auto *emitter = particle_emitter(); attr(emitter, "backend", "gpu");
    auto *color = particle_curve(emitter, "particle-color-curve", "0 1", "1 0 0 0 0 1");
    auto *opacity = particle_curve(emitter, "particle-opacity-curve", "0 1", "1 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    auto *owner = scene3d_particles(root);
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
    const char *bad[] = {"-1 0 0 0 0 1", "1.1 0 0 0 0 1", "1 0 0", "nan 0 0 0 0 1"};
    for (const char *value : bad) {
        attr(color, "values", value);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.time, before.time); EXPECT_EQ(after.sequence, before.sequence);
        EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id); EXPECT_EQ(after.gpu_readbacks, 0u);
    }
    attr(color, "values", "1 0 0 0 0 1"); attr(opacity, "values", "1 -.1");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    attr(opacity, "values", "1 1.1"); EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    attr(opacity, "values", "1 0");
    auto *duplicate = particle_curve(emitter, "particle-opacity-curve", "0 1", "1 1");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(emitter->remove_child(duplicate)); doc.advance_mutation_epoch();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
    EXPECT_EQ(after.gpu_readbacks, 0u); EXPECT_EQ(after.time, before.time);
}
TEST_F(Scene3dTest, ParticlesGpuColorMaximumCapacitySortsAndRecoversWithinRetainedStorage) { check_particle_maximum_storage(true); }

TEST_F(Scene3dTest, ParticlesGpuNoiseConstantAccelerationUsesTheSharedDragIntegral) {
    check_particle_noise_constant(true);
}
TEST_F(Scene3dTest, ParticlesCpuNoiseTemporalKeysEditsRecoveryAndSeekPreserveLocalMotion) {
    check_particle_noise_temporal(false, false);
}
TEST_F(Scene3dTest, ParticlesGpuNoiseTemporalKeysEditsRecoveryAndSeekPreserveLocalMotion) {
    check_particle_noise_temporal(true, false);
}
TEST_F(Scene3dTest, ParticlesCpuNoiseWorldAccelerationIgnoresLaterEmitterMovement) {
    check_particle_noise_temporal(false, true);
}
TEST_F(Scene3dTest, ParticlesGpuNoiseWorldAccelerationIgnoresLaterEmitterMovement) {
    check_particle_noise_temporal(true, true);
}
TEST_F(Scene3dTest, ParticlesCpuNoiseMovesVisibleInstancesAndRecovers) { check_particle_noise_pixels(false); }
TEST_F(Scene3dTest, ParticlesGpuNoiseMovesVisibleInstancesAndRecovers) { check_particle_noise_pixels(true); }
TEST_F(Scene3dTest, ParticlesCpuNoiseFollowsEquivalentTemplates) {
    check_particle_template(false, TEMPLATE_NOISE);
}
TEST_F(Scene3dTest, ParticlesGpuNoiseFollowsEquivalentTemplates) {
    check_particle_template(true, TEMPLATE_NOISE);
}
TEST_F(Scene3dTest, ParticlesCpuNoiseContinuesThroughSceneCollisionResponse) { check_particle_noise_collision(false); }
TEST_F(Scene3dTest, ParticlesGpuNoiseContinuesThroughAnalyticCollisionResponse) { check_particle_noise_collision(true); }
TEST_F(Scene3dTest, ParticlesGpuNoiseHistoryExhaustionKeepsTheLastCompleteDeviceState) {
    check_particle_gpu_history(false, PARTICLE_HISTORY_NOISE);
}
TEST_F(Scene3dTest, ParticlesGpuNoiseRecycledSlotsPruneHistoryAndRecoverCurrentMotion) {
    check_particle_gpu_history(true, PARTICLE_HISTORY_NOISE);
}
TEST_F(Scene3dTest, ParticlesCpuNoiseInsertionAndRemovalKeepExistingMotionContinuous) { check_particle_noise_insertion(false); }
TEST_F(Scene3dTest, ParticlesGpuNoiseInsertionAndRemovalKeepExistingMotionContinuous) { check_particle_noise_insertion(true); }
TEST_F(Scene3dTest, ParticlesGpuNoiseLastRowMatchesCpuAcrossVariableTickRecovery) { check_particle_variable_profile(false); }
TEST_F(Scene3dTest, ParticlesGpuVelocityLastRowMatchesCpuAcrossVariableTickRecovery) { check_particle_variable_profile(true); }

TEST_F(Scene3dTest, ParticlesBridgeNoiseCopiesSeededSamplesAcrossReplay) {
    ParticleBridgeCommand commands[] = {
        {"configureParticleNoise();particleRequest('capabilities')", "particleResult.particles_noise===true"},
        {"particleRequest('step',6)", "particleResult.tick===6&&particleResult.faulted===false"},
        {"particleRequest('read')", "Math.abs(particleResult.emitters[0].samples[0].position[2]+.7337132643127442)<3e-6"},
        {"particleResult.emitters[0].samples[0].position[2]=999;particleRequest('read')",
         "Math.abs(particleResult.emitters[0].samples[0].position[2]+.7337132643127442)<3e-6"},
        {"particleRequest('seek',.6)", "particleResult.tick===6"},
        {"particleRequest('read')", "particleResult.emitters[0].gpu_history_ticks===6n&&"
                                   "Math.abs(particleResult.emitters[0].samples[0].position[2]+.7337132643127442)<3e-6"}};
    check_particle_commands(commands, sizeof(commands) / sizeof(commands[0]));
}

TEST_F(Scene3dTest, ParticlesNoiseAdmissionRejectsMalformedAndRetainedLifetimeDomainsAtomically) {
    particle_clock();
    auto *emitter = particle_emitter();
    attr(emitter, "backend", "gpu");
    attr(emitter, "lifetime", "1000");
    auto *noise = particle_noise(emitter);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    auto *owner = scene3d_particles(root);
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
    const char *keys[] = {"strength", "strength", "strength", "frequency", "frequency", "frequency"};
    const char *bad[] = {"-1 0 0", "1000001 0 0", "1 2", "-1", "1025", "nan"};
    for (unsigned i = 0; i < 6; i++) {
        attr(noise, keys[i], bad[i]);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr) << bad[i];
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.time, before.time); EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
        EXPECT_EQ(after.gpu_readbacks, 0u);
        attr(noise, keys[i], !strcmp(keys[i], "frequency") ? "2" : "2 4 8");
    }
    auto *duplicate = particle_noise(emitter);
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(emitter->remove_child(duplicate));
    doc.advance_mutation_epoch();
    attr(emitter, "lifetime", "1"); attr(noise, "frequency", "1024");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr); // old lifetime still exceeds the lattice domain
    attr(noise, "frequency", "2");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(emitter->remove_child(noise));
    doc.advance_mutation_epoch();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
    EXPECT_EQ(after.live, before.live); EXPECT_EQ(after.sequence, before.sequence);
    EXPECT_EQ(after.gpu_history_ticks, 0u);
}

TEST_F(Scene3dTest, DocumentListenerRetirementReleasesOnlyItsOwnNativePins) {
    auto *loaded = load_page("test/scene3d/particles-cpu.html");
    ASSERT_NE(loaded, nullptr);
    dom_observe_native_pins(loaded);
    ASSERT_FALSE(item_is_error(run_js(
        "globalThis.listenerPeer=document.implementation.createHTMLDocument('peer');"
        "globalThis.listenerHits=0;globalThis.pinListener=()=>listenerHits++;"
        "document.body.addEventListener('retire-pin',pinListener);"
        "listenerPeer.body.addEventListener('retire-pin',pinListener)")));
    auto *body = radiant_document_body_element(loaded);
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(dom_node_pin_count(loaded, dom_node_ref(body), DOM_NODE_PIN_EVENT_QUEUE), 1u);
    dom_events_release_document(loaded);
    EXPECT_EQ(dom_node_pin_count(loaded, dom_node_ref(body), DOM_NODE_PIN_EVENT_QUEUE), 0u);
    EXPECT_TRUE(dom_event_type_has_js_listeners("retire-pin"));
    EXPECT_TRUE(ItemReader(run_js(
        "document.body.dispatchEvent(new Event('retire-pin'));"
        "listenerPeer.body.dispatchEvent(new Event('retire-pin'));listenerHits===1").to_const()).asBool());
    dom_events_release_document(loaded);
    EXPECT_EQ(dom_node_pin_count(loaded, dom_node_ref(body), DOM_NODE_PIN_EVENT_QUEUE), 0u);
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticSweepsPlanesAndSpheresWithoutTickReadback) {
    auto *plane = particle_analytic_stage();
    auto *sphere = particle_emitter("sphere");
    attr(sphere, "backend", "gpu");
    attr(sphere, "velocity", "0 -20 0");
    auto *collision = element("particle-collision", sphere);
    attr(collision, "profile", "analytic"); attr(collision, "radius", ".05"); attr(collision, "restitution", "1");
    auto *volume = element("particle-sphere", collision); attr(volume, "center", "0 -2 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    for (auto *emitter : {plane, sphere}) {
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
        EXPECT_EQ(view.gpu_readbacks, 0u);
        Scene3dParticleSample sample;
        ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), emitter, 0, &sample));
        EXPECT_NEAR(sample.position.y, .101, 2e-5);
        EXPECT_NEAR(sample.velocity.y, 20, 2e-5);
        EXPECT_EQ(sample.collision_status, 0u);
    }
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticSlideFrictionAndGravityKeepTheContactOutsideThePlane) {
    DomElement *collision;
    auto *emitter = particle_analytic_stage("plane", "slide", &collision);
    attr(emitter, "velocity", "2 -20 0"); attr(collision, "friction", ".25");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    Scene3dParticleSample sample;
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_NEAR(sample.position.x, .17375, 2e-5);
    EXPECT_NEAR(sample.position.y, -.949, 2e-5);
    EXPECT_NEAR(sample.velocity.x, 1.5, 2e-5);
    EXPECT_NEAR(sample.velocity.y, 0, 2e-5);
    attr(emitter, "gravity", "0 -10 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 4));
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_GE(sample.position.y, -.95001);
    EXPECT_EQ(sample.collision_status, 0u);
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticRepeatedImpactsStopAtTheDeclaredBudget) {
    DomElement *collision;
    auto *emitter = particle_analytic_stage("plane", "bounce", &collision);
    attr(emitter, "velocity", "0 -100 0"); attr(collision, "max-impacts", "8");
    auto *ceiling = element("particle-plane", collision);
    attr(ceiling, "normal", "0 -1 0"); attr(ceiling, "offset", "-1");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    Scene3dParticleSample sample;
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, .505, 2e-4); EXPECT_NEAR(sample.velocity.y, 100, 1e-5);
    attr(collision, "max-impacts", "1");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_seek(root, 2));
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, -.949, 2e-5);
    EXPECT_EQ(sample.velocity.y, 0); EXPECT_EQ(sample.collision_status, 1u);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, -.949, 2e-5); EXPECT_EQ(sample.collision_status, 1u);
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticInitialOverlapsHaveAnObservableStoppedState) {
    DomElement *collision;
    auto *emitter = particle_analytic_stage("plane", "bounce", &collision);
    attr(collision->first_child->as_element(), "offset", ".1");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), emitter, 0, &sample));
    EXPECT_EQ(sample.position.y, 0); EXPECT_EQ(sample.velocity.y, 0); EXPECT_EQ(sample.collision_status, 2u);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), emitter, 0, &sample));
    EXPECT_EQ(sample.position.y, 0); EXPECT_EQ(sample.collision_status, 2u);
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticRecoveryReplaysDeviceMotionAndCompatibleEditsCheckpointIt) {
    DomElement *collision;
    auto *emitter = particle_analytic_stage("plane", "bounce", &collision);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 8));
    auto *owner = scene3d_particles(root);
    Scene3dParticleSample before, after;
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &before));
    Scene3dEmitterView initial, recovered;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &initial));
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &recovered));
    EXPECT_EQ(recovered.gpu_readbacks, initial.gpu_readbacks);
    EXPECT_EQ(recovered.gpu_recoveries, initial.gpu_recoveries + 1);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &after));
    EXPECT_NEAR(after.position.y, before.position.y, 2e-5);
    EXPECT_NEAR(after.velocity.y, before.velocity.y, 2e-5);
    attr(collision->first_child->as_element(), "offset", "-2");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &after));
    EXPECT_NEAR(after.position.y, before.position.y, 2e-5);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &after));
    EXPECT_NEAR(after.position.y, before.position.y + 2, 3e-5);
    ASSERT_TRUE(scene3d_seek(root, 2));
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &after));
    EXPECT_NEAR(after.position.y, -1.899, 3e-5);
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticAdmissionRejectsBadVolumesWithoutReplacingPlayback) {
    DomElement *collision;
    auto *emitter = particle_analytic_stage("plane", "bounce", &collision);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    auto *owner = scene3d_particles(root);
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
    const char *fields[] = {"profile", "radius", "response", "events", "max-impacts", "initial-overlap"};
    const char *invalid[] = {"scene", "0", "kill", "true", "17", "project"};
    const char *valid[] = {"analytic", ".05", "bounce", "false", "4", "stop"};
    for (unsigned i = 0; i < 6; i++) {
        attr(collision, fields[i], invalid[i]);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.time, before.time); EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
        attr(collision, fields[i], valid[i]);
    }
    attr(collision->first_child->as_element(), "normal", "0 0 0");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    attr(collision->first_child->as_element(), "normal", "0 2 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticWorldSphereReflectsAnObliqueImpactAndKeepsFrozenBirths) {
    auto *emitter = particle_analytic_stage("sphere");
    attr(emitter, "space", "world"); attr(emitter, "position", ".63 0 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    attr(emitter, "position", "100 100 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dParticleSample sample;
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    // the 3:4:5 contact normal is (.6,.8); reflection adds (19.2,25.6) to the incoming velocity.
    EXPECT_NEAR(sample.position.x, 1.437, 2e-4); EXPECT_NEAR(sample.position.y, -.924, 2e-4);
    EXPECT_NEAR(sample.velocity.x, 19.2, 2e-4); EXPECT_NEAR(sample.velocity.y, 5.6, 2e-4);
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_LE(view.lo.x, sample.position.x); EXPECT_GE(view.hi.x, sample.position.x);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_NEAR(sample.position.x, 1.437, 2e-4);
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticRecoveryRetainsTheActualVariableTickPartition) {
    auto *emitter = particle_analytic_stage();
    attr(emitter, "drag", "2"); attr(emitter, "gravity", "1 -3 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *runtime = scene3d_runtime(root);
    particle_variable_ticks(runtime);
    auto *owner = scene3d_particles(root);
    Scene3dParticleSample before, after;
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &before));
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &after));
    EXPECT_NEAR(before.position.x, after.position.x, 2e-5);
    EXPECT_NEAR(before.position.y, after.position.y, 2e-5);
    EXPECT_NEAR(before.velocity.y, after.velocity.y, 2e-5);
    EXPECT_EQ(before.collision_status, after.collision_status);
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticHistoryExhaustionKeepsTheLastCompleteDeviceState) { check_particle_gpu_history(false, PARTICLE_HISTORY_ANALYTIC); }

TEST_F(Scene3dTest, ParticlesGpuAnalyticReusedSlotsPruneExpiredHistoryAndRecoverTheCurrentBirth) { check_particle_gpu_history(true, PARTICLE_HISTORY_ANALYTIC); }

TEST_F(Scene3dTest, ParticlesBridgeAnalyticCopiesDeviceCollisionStateAcrossReplay) {
    ParticleBridgeCommand commands[] = {
        {"configureParticleAnalytic();particleRequest('capabilities')", "particleResult.particles_gpu_analytic_collision===true"},
        {"particleRequest('step',2)", "particleResult.tick===2&&particleResult.faulted===false"},
        {"particleRequest('read')", "Math.abs(particleResult.emitters[0].samples[0].position[1]-.101)<2e-5&&"
                                   "particleResult.emitters[0].samples[0].velocity[1]===20&&"
                                   "particleResult.emitters[0].samples[0].collision_status==='running'"},
        {"particleResult.emitters[0].samples[0].position[1]=999;particleRequest('read')",
         "Math.abs(particleResult.emitters[0].samples[0].position[1]-.101)<2e-5"},
        {"particleRequest('seek',.2)", "particleResult.tick===2"},
        {"particleRequest('read')", "particleResult.emitters[0].gpu_history_ticks===2n&&"
                                   "Math.abs(particleResult.emitters[0].samples[0].position[1]-.101)<2e-5"}};
    check_particle_commands(commands, sizeof(commands) / sizeof(commands[0]));
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticRejectedPeerStagesRestoreVisibleBirthFramesAndHistory) {
    auto *emitter = particle_analytic_stage();
    attr(emitter, "space", "world"); attr(emitter, "velocity", "0 0 0");
    attr(emitter, "rate", "10"); attr(emitter, "capacity", "1"); attr(emitter, "overflow", "recycle-oldest");
    auto *sheet = particle_sheet(emitter, "fps"); attr(sheet, "fps", "0");
    auto *color = particle_curve(emitter, "particle-color-curve", "0 1", "1 0 0 1 0 0");
    auto *peer = particle_emitter("peer");
    attr(peer, "backend", "gpu"); attr(peer, "velocity", "3e38 0 0"); attr(peer, "gravity", "3e38 0 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    pixel(snapshot(), 70, 64, 0, 0, 0, 0);
    auto *owner = scene3d_particles(root);
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
    attr(emitter, "scale", "4 4 4"); attr(color, "values", "0 0 1 0 0 1");
    attr(sheet, "columns", "4"); attr(sheet, "rows", "1"); attr(sheet, "first", "3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
    EXPECT_EQ(after.time, before.time); EXPECT_EQ(after.gpu_history_ticks, before.gpu_history_ticks);
    EXPECT_EQ(after.sheet_columns, 2u);
    pixel(snapshot(), 70, 64, 0, 0, 0, 0);
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample)); EXPECT_FLOAT_EQ(sample.color[0], 1); EXPECT_EQ(sample.frame, 0u);
    scene3d_context_lost(root);
    pixel(snapshot(), 70, 64, 0, 0, 0, 0);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample)); EXPECT_FLOAT_EQ(sample.color[0], 1); EXPECT_EQ(sample.frame, 0u);
}

TEST_F(Scene3dTest, ParticlesGpuAnalyticMaximumSlotsAndVolumesRecoverTheLastDeviceRow) {
    DomElement *collision;
    auto *emitter = particle_analytic_stage("plane", "bounce", &collision);
    attr(emitter, "capacity", "16384"); attr(emitter, "burst", "0"); attr(emitter, "rate", "40960");
    attr(collision, "max-impacts", "16");
    for (unsigned i = 1; i < SCENE3D_PARTICLE_ANALYTIC_LIMIT; i++) {
        auto *plane = element("particle-plane", collision); attr(plane, "offset", "-100");
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 4));
    auto *owner = scene3d_particles(root);
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.live, SCENE3D_INSTANCE_LIMIT); EXPECT_EQ(view.gpu_readbacks, 0u);
    Scene3dParticleSample before[4], after[4];
    ASSERT_TRUE(scene3d_particles_samples(owner, emitter, SCENE3D_INSTANCE_LIMIT - 4, 4, before));
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_samples(owner, emitter, SCENE3D_INSTANCE_LIMIT - 4, 4, after));
    for (unsigned i = 0; i < 4; i++) {
        EXPECT_EQ(before[i].sequence, after[i].sequence); EXPECT_EQ(after[i].position.y, 0);
        EXPECT_EQ(after[i].velocity.y, -20); EXPECT_EQ(after[i].collision_status, 0u);
    }
    auto *excess = element("particle-plane", collision); attr(excess, "offset", "-100");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view)); EXPECT_EQ(view.live, SCENE3D_INSTANCE_LIMIT);
}

TEST_F(Scene3dTest, ParticlesRejectWholeEmitterStepsBeforePublishingCapacityOrSpawnOverflow) {
    particle_clock();
    auto *first = particle_emitter("first");
    auto *second = particle_emitter("second");
    attr(second, "overflow", "error");
    attr(second, "capacity", "1");
    attr(second, "burst", "2");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    auto generation = scene3d_particles_generation(owner);
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    for (auto *emitter : {first, second}) {
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
        EXPECT_EQ(view.live, 0u);
        EXPECT_EQ(view.sequence, 0u);
        EXPECT_EQ(view.time, 0);
    }
    EXPECT_EQ(scene3d_particles_generation(owner), generation);
    attr(second, "burst", "1");
    ASSERT_TRUE(scene3d_seek(root, 1)) << scene3d_diagnostic(root);
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, first, &view));
    EXPECT_EQ(view.live, 1u);
    attr(second, "rate", "100000");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto sequence = view.sequence;
    char diagnostic[256] = {};
    EXPECT_EQ(scene3d_particles_replay(owner, 1, .1, diagnostic, sizeof(diagnostic)), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, first, &view));
    EXPECT_EQ(view.sequence, sequence);
    EXPECT_EQ(view.live, 1u);
}

TEST_F(Scene3dTest, ParticlesRetainCompatibleEditsRejectBadDescriptionsAndRetireDetachedEmitters) {
    particle_clock();
    auto *emitter = particle_emitter();
    attr(emitter, "rate", "10");
    attr(emitter, "burst", "0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
    attr(emitter, "rate", "20");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
    EXPECT_EQ(after.matrices, before.matrices);
    EXPECT_EQ(after.time, before.time);
    EXPECT_EQ(after.sequence, before.sequence);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
    EXPECT_EQ(after.sequence, 3u);
    EXPECT_EQ(after.live, 3u);
    const char *bad_seeds[] = {"-1", "+1", "1.5", "18446744073709551616"};
    auto generation = scene3d_particles_generation(owner);
    for (const char *seed : bad_seeds) {
        attr(emitter, "seed", seed);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr) << seed;
        EXPECT_EQ(scene3d_particles_generation(owner), generation);
    }
    Scene3dRuntimeStats clock = {};
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root), &clock));
    EXPECT_FALSE(clock.faulted);
    attr(emitter, "seed", "18446744073709551615");
    attr(emitter, "capacity", "16");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
    EXPECT_EQ(after.live, 0u);
    EXPECT_EQ(after.sequence, 0u);
    ASSERT_TRUE(root->remove_child(emitter));
    mutated();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    EXPECT_FALSE(scene3d_particles_view(owner, emitter, &after));
}

TEST_F(Scene3dTest, ParticlesUseFixedTicksAndRunAfterPhysicsInsteadOfFractionalAnimationSampling) {
    particle_clock();
    auto *emitter = particle_emitter();
    auto *object = element("group", root);
    attr(object, "id", "animated");
    auto *track = layer_track("clip", "animated.position", "0 0 0 1 0 0");
    attr(track->parent->as_element(), "autoplay", "true");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .05));
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
    EXPECT_EQ(view.live, 0u);
    EXPECT_NEAR(scene3d_animation_action(scene3d_animations(root), "clip")->time, 0, 1e-12);
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .05));
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
    EXPECT_EQ(view.live, 1u);
    EXPECT_NEAR(view.time, .1, 1e-12);
    ASSERT_TRUE(scene3d_runtime_pause(runtime, true));
    ASSERT_TRUE(scene3d_runtime_advance(runtime, 1));
    Scene3dEmitterView paused;
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &paused));
    EXPECT_EQ(paused.time, view.time);
}

TEST_F(Scene3dTest, ParticlesReachPixelsKeepInstanceResourcesAndSurviveContextRecovery) {
    particle_clock();
    auto *emitter = particle_emitter();
    attr(emitter, "velocity", "1 0 0");
    pixel(snapshot(), 64, 64, 0, 0, 0, 0);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    pixel(snapshot(), 64, 64, 255, 0, 0);
    Scene3dStats before = {}, after = {};
    ASSERT_TRUE(scene3d_stats(root, &before));
    for (unsigned n = 0; n < 4; n++) {
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        ASSERT_NE(snapshot(), nullptr);
    }
    pixel(snapshot(), 64, 64, 0, 0, 0, 0);
    pixel(snapshot(), 70, 64, 255, 0, 0);
    ASSERT_TRUE(scene3d_stats(root, &after));
    EXPECT_EQ(before.graphics.resources, after.graphics.resources);
    EXPECT_EQ(before.graphics.allocated_bytes, after.graphics.allocated_bytes);
    EXPECT_EQ(before.projection_generation, after.projection_generation);
    Scene3dParticleSample sample, recovered;
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), emitter, 0, &sample));
    scene3d_context_lost(root);
    pixel(snapshot(), 70, 64, 255, 0, 0);
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), emitter, 0, &recovered));
    EXPECT_FLOAT_EQ(sample.position.x, recovered.position.x);
    EXPECT_EQ(sample.sequence, recovered.sequence);
    ASSERT_TRUE(scene3d_seek(root, 5));
    pixel(snapshot(), 70, 64, 255, 0, 0);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 16));
    pixel(snapshot(), 70, 64, 0, 0, 0, 0);
}

TEST_F(Scene3dTest, ParticlesFiniteAndLoopingEmissionUseBoundedTickBirthsAndSourceQuotas) {
    particle_clock();
    auto *once = particle_emitter("once");
    auto *loop = particle_emitter("loop");
    attr(once, "duration", ".1");
    attr(once, "loop", "false");
    attr(loop, "duration", ".1");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 4));
    Scene3dEmitterView a, b;
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), once, &a));
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), loop, &b));
    EXPECT_EQ(a.sequence, 1u);
    EXPECT_EQ(b.sequence, 5u);
    const char *attributes[] = {"capacity", "space", "backend", "overflow"};
    const char *invalid[] = {"0", "unknown-space", "unknown", "silently-grow"};
    const char *repair[] = {"8", "local", "cpu", "drop-new"};
    auto generation = scene3d_particles_generation(scene3d_particles(root));
    for (unsigned i = 0; i < 4; i++) {
        attr(once, attributes[i], invalid[i]);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        EXPECT_EQ(scene3d_particles_generation(scene3d_particles(root)), generation);
        attr(once, attributes[i], repair[i]);
    }
    auto *curve = element("particle-size-curve", once);
    attr(curve, "times", "0 .5 .5 1");
    attr(curve, "values", "1 1 1 1");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(once->remove_child(curve));
    mutated();
    attr(loop, "id", "once");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    attr(loop, "id", "loop");
    for (unsigned i = 0; i < 5; i++) {
        char id[24];
        snprintf(id, sizeof(id), "large-%u", i);
        auto *emitter = particle_emitter(id);
        attr(emitter, "capacity", "16384");
    }
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root), "storage quota"), nullptr);
    EXPECT_EQ(scene3d_particles_generation(scene3d_particles(root)), generation);
}

TEST_F(Scene3dTest, ParticlesFollowEquivalentTemplateRebuildsAndRejectStaleReplayCandidates) {
    check_particle_template(false);
}
TEST_F(Scene3dTest, ParticlesGpuFollowTemplatesAndRejectStaleReplays) { check_particle_template(true); }

TEST_F(Scene3dTest, RuntimeParticlesFollowPhysicsAndHonorTheAlreadySampledAnimationFraction) {
    struct Probe {
        double animation = 0, particles = 0;
        bool physics = false, ordered = false;
    } probe;
    struct Owner {
        Scene3dRuntime *runtime;
        ~Owner() { scene3d_runtime_destroy(runtime); }
    } owner = {scene3d_runtime_create(root)};
    ASSERT_NE(owner.runtime, nullptr);
    auto *runtime = owner.runtime;
    ASSERT_TRUE(scene3d_runtime_configure(runtime, .1, 8));
    ASSERT_TRUE(scene3d_runtime_bind(runtime, SCENE3D_TICK_ANIMATION, &probe, [](void *data, double delta) {
        ((Probe *)data)->animation += delta;
        return SCENE3D_TICK_ACTIVE;
    }));
    ASSERT_TRUE(scene3d_runtime_enable(runtime, SCENE3D_TICK_ANIMATION, &probe, true));
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .15));
    EXPECT_NEAR(probe.animation, .15, 1e-12);
    ASSERT_TRUE(scene3d_runtime_bind(runtime, SCENE3D_TICK_PHYSICS, &probe, [](void *data, double) {
        ((Probe *)data)->physics = true;
        return SCENE3D_TICK_ACTIVE;
    }));
    ASSERT_TRUE(scene3d_runtime_bind(runtime, SCENE3D_TICK_PARTICLES, &probe, [](void *data, double delta) {
        auto *probe = (Probe *)data;
        probe->particles += delta;
        probe->ordered = probe->physics;
        return SCENE3D_TICK_ACTIVE;
    }));
    ASSERT_TRUE(scene3d_runtime_enable(runtime, SCENE3D_TICK_PHYSICS, &probe, true));
    ASSERT_TRUE(scene3d_runtime_enable(runtime, SCENE3D_TICK_PARTICLES, &probe, true));
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .05));
    EXPECT_TRUE(probe.ordered);
    EXPECT_NEAR(probe.particles, .1, 1e-12);
    EXPECT_NEAR(probe.animation, .2, 1e-12);
}

TEST_F(Scene3dTest, ParticlesCpuRotationCurvesTurnAsymmetricMeshesAndRecover) { check_particle_rotation_pixels(false); }
TEST_F(Scene3dTest, ParticlesGpuRotationCurvesTurnAsymmetricMeshesAndRecover) { check_particle_rotation_pixels(true); }

TEST_F(Scene3dTest, ParticlesCpuRotationSamplesPreserveMotionAcrossEditsRecoveryAndSeek) {
    check_particle_rotation_samples(false, false);
}
TEST_F(Scene3dTest, ParticlesGpuRotationSamplesPreserveMotionAcrossEditsRecoveryAndSeek) {
    check_particle_rotation_samples(true, false);
}
TEST_F(Scene3dTest, ParticlesCpuRotationCurvesComposeInsideAffineWorldBirths) {
    check_particle_rotation_samples(false, true);
}
TEST_F(Scene3dTest, ParticlesGpuRotationCurvesComposeInsideAffineWorldBirths) {
    check_particle_rotation_samples(true, true);
}
TEST_F(Scene3dTest, ParticlesCpuRotationCurvesFollowEquivalentTemplates) {
    check_particle_template(false, TEMPLATE_ROTATION);
}
TEST_F(Scene3dTest, ParticlesGpuRotationCurvesFollowEquivalentTemplates) {
    check_particle_template(true, TEMPLATE_WORLD | TEMPLATE_ROTATION);
}
TEST_F(Scene3dTest, ParticlesRotationCurveAdmissionKeepsLiveBuffersOnMalformedOrDuplicateKeys) {
    particle_clock();
    auto *emitter = particle_emitter();
    auto *curve = particle_rotation_curve(emitter);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
    const char *names[] = {"times", "values", "times", "values", "times", "times"};
    const char *invalid[] = {"0 .2 .2 1",
                             "0 0 0",
                             "0 .2 .8 .9",
                             "0 0 nan 2 -4 6 -4 2 -6 0 0 0",
                             "0 .1 .2 .3 .4 .5 .6 .65 .7 .75 .8 .85 .9 .93 .95 .97 1",
                             "-1 .2 .8 1"};
    for (unsigned i = 0; i < 6; i++) {
        attr(curve, names[i], invalid[i]);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.time, before.time);
        EXPECT_EQ(after.matrices, before.matrices);
        EXPECT_EQ(after.sequence, before.sequence);
        attr(curve, "times", "0 .2 .8 1");
        attr(curve, "values", "0 0 0 2 -4 6 -4 2 -6 0 0 0");
    }
    auto *duplicate = particle_rotation_curve(emitter);
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(emitter->remove_child(duplicate));
    mutated();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
}

TEST_F(Scene3dTest, ParticlesCpuRotationSixteenKeysReachSecondDeviceRow) { check_particle_rotation_rows(false); }
TEST_F(Scene3dTest, ParticlesGpuRotationSixteenKeysReachSecondDeviceRow) { check_particle_rotation_rows(true); }
TEST_F(Scene3dTest, ParticlesCpuRotationBoundsKeepOffsetGeometryVisible) {
    check_particle_rotation_offset_bounds(false);
}
TEST_F(Scene3dTest, ParticlesGpuRotationBoundsKeepOffsetGeometryVisible) {
    check_particle_rotation_offset_bounds(true);
}
TEST_F(Scene3dTest, ParticlesCpuRotationCurvesTurnShadowSilhouettes) { check_particle_rotation_shadows(false); }
TEST_F(Scene3dTest, ParticlesGpuRotationCurvesTurnShadowSilhouettes) { check_particle_rotation_shadows(true); }
TEST_F(Scene3dTest, ParticlesBridgeRotationCpuCopiesNativeOrientationsAcrossReplay) {
    check_particle_rotation_bridge(false);
}
TEST_F(Scene3dTest, ParticlesBridgeRotationGpuCopiesNativeOrientationsAcrossReplay) {
    check_particle_rotation_bridge(true);
}

TEST_F(Scene3dTest, ParticleBufferUpdatesKeepNativeAllocationAndIndexedValidationInSync) {
    struct Owner {
        NativeGlContext *graphics;
        ~Owner() { native_gl_destroy(graphics); }
    } owner = {native_gl_create(true, nullptr, 0)};
    auto *graphics = owner.graphics;
    ASSERT_NE(graphics, nullptr);
    float positions[] = {-1, -1, 1, -1, 0, 1};
    uint32_t indices[] = {0, 1, 2};
    auto buffer = native_gl_buffer(graphics, positions, sizeof(positions), false);
    auto index = native_gl_buffer(graphics, indices, sizeof(indices));
    NativeGlAttribute attribute = {buffer, 0, 2, 2 * sizeof(float), 0, 0};
    auto vertices = native_gl_vertices(graphics, &attribute, 1, index);
    auto program = native_gl_program(
        graphics, "#version 330 core\nlayout(location=0) in vec2 p;void main(){gl_Position=vec4(p,0,1);}",
        "#version 330 core\nout vec4 result;void main(){result=vec4(1,0,0,1);}");
    auto target = native_gl_target(graphics, 32, 32);
    NativeGlStats before, after;
    ASSERT_TRUE(native_gl_stats(graphics, &before));
    const float clear[] = {0, 0, 0, 0};
    ASSERT_TRUE(native_gl_begin(graphics, target, clear));
    NativeGlDraw draw = {program, vertices, 3, 1, true, false, 2, false};
    ASSERT_TRUE(native_gl_draw(graphics, &draw));
    auto *image = native_gl_snapshot(graphics, target);
    pixel(image, 16, 16, 255, 0, 0);
    image_surface_destroy(image);
    uint32_t outside = 3;
    ASSERT_TRUE(native_gl_buffer_update(graphics, index, &outside, sizeof(outside), 2 * sizeof(outside)));
    EXPECT_FALSE(native_gl_draw(graphics, &draw));
    ASSERT_TRUE(native_gl_buffer_update(graphics, index, indices, sizeof(indices)));
    EXPECT_FALSE(native_gl_buffer_update(graphics, buffer, positions, sizeof(positions), 1));
    EXPECT_FALSE(native_gl_buffer_update(graphics, target, positions, sizeof(positions)));
    EXPECT_FALSE(native_gl_buffer_update(graphics, buffer, nullptr, 1));
    EXPECT_FALSE(native_gl_buffer_update(graphics, buffer, positions, 1, SIZE_MAX));
    EXPECT_TRUE(native_gl_buffer_update(graphics, buffer, nullptr, 0, sizeof(positions)));
    for (unsigned i = 0; i < 3; i++)
        positions[i * 2] += 3;
    ASSERT_TRUE(native_gl_buffer_update(graphics, buffer, positions, sizeof(positions)));
    ASSERT_TRUE(native_gl_begin(graphics, target, clear));
    ASSERT_TRUE(native_gl_draw(graphics, &draw));
    image = native_gl_snapshot(graphics, target);
    pixel(image, 16, 16, 0, 0, 0, 0);
    image_surface_destroy(image);
    ASSERT_TRUE(native_gl_stats(graphics, &after));
    EXPECT_EQ(before.resources, after.resources);
    EXPECT_EQ(before.allocated_bytes, after.allocated_bytes);
}

TEST_F(Scene3dTest, ParticlesBridgeCopiesSnapshotsAndReplaysCurrentAuthoredDescriptions) {
    check_particle_bridge(false);
}
TEST_F(Scene3dTest, ParticlesBridgeGpuCopiesDeviceQueriesAndReplaysCurrentAuthoredDescriptions) {
    check_particle_bridge(true);
}

TEST_F(Scene3dTest, ParticlesIdleEmittersDoNotLoseTheirEmissionWindowWhenPeersAreActive) {
    particle_clock();
    auto *idle = particle_emitter("idle");
    attr(idle, "burst", "0");
    attr(idle, "duration", ".1");
    attr(idle, "loop", "false");
    auto *peer = particle_emitter("peer");
    attr(peer, "rate", "10");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *runtime = scene3d_runtime(root);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 3));
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, idle, &view));
    EXPECT_DOUBLE_EQ(view.time, 0);
    attr(idle, "rate", "10");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_particles_view(owner, idle, &view));
    EXPECT_NEAR(view.time, .1, 1e-12);
    EXPECT_EQ(view.live, 1u);
    EXPECT_EQ(view.sequence, 1u);
}

TEST_F(Scene3dTest, ParticlesCpuSceneSphereCollisionBouncesFromTheAdmittedWorld) {
    auto stage = particle_collision_stage();
    auto *emitter = stage.emitter;
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, .101, 1e-4);
    EXPECT_NEAR(sample.velocity.y, 20, 1e-5);
    pixel(snapshot(), 64, 46, 255, 0, 0);
    pixel(snapshot(), 64, 80, 0, 0, 0, 0);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionSlidesSettlesAndKeepsFiniteImpactBudgets) {
    auto stage = particle_collision_stage("slide");
    attr(stage.emitter, "velocity", "10 -20 0");
    attr(stage.emitter, "gravity", "0 -10 0");
    attr(stage.collision, "friction", ".5");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(owner, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, -.949, 1e-5);
    EXPECT_NEAR(sample.velocity.x, 5, 1e-5);
    EXPECT_NEAR(sample.velocity.y, 0, 1e-6);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 10));
    ASSERT_TRUE(scene3d_particles_sample(owner, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, -.949, 1e-5);
    EXPECT_NEAR(sample.velocity.y, 0, 1e-6);
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    EXPECT_GE(view.collisions, 10u);
    EXPECT_EQ(view.killed, 0u);
    EXPECT_GT(view.collision_queries, view.collisions);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionRespectsGroupsAndSensorAdmission) {
    auto stage = particle_collision_stage();
    ASSERT_TRUE(stage.body->remove_child(stage.collider));
    MarkBuilder builder(doc.input);
    Item groups = builder.map().put("membership", builder.createInt(2)).final();
    Item shape = builder.element("collider")
                     .attr("id", builder.createStringItem("floor-shape"))
                     .attr("shape", builder.createStringItem("box"))
                     .attr("size", builder.createStringItem("20 1 20"))
                     .attr("groups", groups)
                     .final();
    stage.collider = build_dom_tree_from_element(shape.element, &doc, stage.body);
    ASSERT_NE(stage.collider, nullptr);
    mutated();
    attr(stage.collision, "filter", "1");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    auto *owner = scene3d_particles(root);
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(owner, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, -2, 1e-6);
    attr(stage.collision, "filter", "2");
    ASSERT_TRUE(scene3d_seek(root, 2)) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, .101, 1e-4);
    attr(stage.collider, "sensor", "true");
    ASSERT_TRUE(scene3d_seek(root, 2));
    ASSERT_TRUE(scene3d_particles_sample(owner, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, -2, 1e-6);
    attr(stage.collision, "sensors", "true");
    ASSERT_TRUE(scene3d_seek(root, 2));
    ASSERT_TRUE(scene3d_particles_sample(owner, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, .101, 1e-4);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionUsesWorldRadiusAndTransformsResponseBackToLocalSpace) {
    auto stage = particle_collision_stage();
    attr(stage.emitter, "scale", "2 3 4");
    attr(stage.emitter, "rotation", "0 1.5707963267948966 0");
    attr(stage.emitter, "velocity", "1 -6.666666666666667 0");
    attr(stage.collision, "friction", ".5");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.x, .07375, 1e-5);
    EXPECT_NEAR(sample.position.y, .101 / 3, 1e-5);
    EXPECT_NEAR(sample.velocity.x, .5, 1e-5);
    EXPECT_NEAR(sample.velocity.y, 20.0 / 3, 1e-5);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionCanExcludeItsAncestorBodyAndMakesOverlapPolicyExplicit) {
    auto stage = particle_collision_stage();
    auto *carrier = element("rigid-body", root);
    attr(carrier, "id", "carrier");
    attr(carrier, "type", "fixed");
    attr(carrier, "position", "0 1 0");
    auto *collider = element("collider", carrier);
    attr(collider, "id", "carrier-shape");
    attr(collider, "shape", "box");
    attr(collider, "size", "2 2 2");
    ASSERT_TRUE(root->remove_child(stage.emitter));
    ASSERT_TRUE(carrier->append_child(stage.emitter));
    attr(stage.emitter, "position", "0 0 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    Scene3dParticleSample sample;
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, .101, 1e-4);
    attr(stage.collision, "ignore-owner", "false");
    ASSERT_TRUE(scene3d_seek(root, 1));
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    EXPECT_EQ(view.live, 0u);
    EXPECT_EQ(view.killed, 1u);
    EXPECT_EQ(view.pending_events, 0u);
    attr(stage.collision, "initial-overlap", "error");
    auto before = view.time;
    EXPECT_FALSE(scene3d_seek(root, 1));
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    EXPECT_EQ(view.time, before);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionQueueOverflowRejectsEveryEmitterBeforePublishing) {
    auto stage = particle_collision_stage("kill");
    attr(stage.collision, "event-capacity", "1");
    attr(stage.emitter, "burst", "2");
    auto *peer = particle_emitter("peer");
    attr(peer, "backend", "gpu");
    attr(peer, "velocity", "1 0 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, peer, &before));
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, peer, &after));
    EXPECT_EQ(after.time, before.time);
    EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
    EXPECT_EQ(after.gpu_passes, before.gpu_passes);
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &after));
    EXPECT_EQ(after.live, 2u);
    EXPECT_EQ(after.pending_events, 0u);
    EXPECT_EQ(after.collisions, 0u);
    EXPECT_NE(strstr(scene3d_particles_diagnostic(owner), "queue capacity"), nullptr);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionReplaySamplesPrivateMovingBodiesWithoutChangingTheDisplay) {
    auto stage = particle_collision_stage();
    attr(stage.body, "type", "kinematic-velocity");
    attr(stage.body, "linear-velocity", "0 1 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 6));
    Scene3dMatrix before, after;
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &before));
    auto identity = scene3d_physics_world_identity(scene3d_physics(root));
    char diagnostic[256] = {};
    auto *candidate = scene3d_particles_replay(owner, 2, .1, diagnostic, sizeof(diagnostic));
    ASSERT_NE(candidate, nullptr) << diagnostic;
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(candidate, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, .626, 1e-4);
    EXPECT_NEAR(sample.velocity.y, 22, 1e-5);
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &after));
    EXPECT_FLOAT_EQ(after.v[13], before.v[13]);
    EXPECT_EQ(scene3d_physics_world_identity(scene3d_physics(root)), identity);
    scene3d_particles_destroy(candidate);
    ASSERT_TRUE(scene3d_seek(root, 2)) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, .626, 1e-4);
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &after));
    EXPECT_NEAR(after.v[13], -.3, 1e-5);
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    EXPECT_EQ(view.pending_events, 0u);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionReplayUsesPrivateAnimatedEmitterFrames) {
    auto stage = particle_collision_stage();
    auto *group = element("group", root);
    attr(group, "id", "particle-frame");
    ASSERT_TRUE(root->remove_child(stage.emitter));
    ASSERT_TRUE(group->append_child(stage.emitter));
    attr(stage.emitter, "position", "0 0 0");
    attr(stage.emitter, "velocity", "0 0 0");
    auto *track = layer_track("move-frame", "particle-frame.position", "0 1 0 0 -1 0");
    attr(track->parent->as_element(), "autoplay", "true");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    Scene3dEmitterView live, replayed;
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &live));
    ASSERT_EQ(live.live, 1u);
    char diagnostic[256] = {};
    auto *candidate = scene3d_particles_replay(owner, 5, .1, diagnostic, sizeof(diagnostic));
    ASSERT_NE(candidate, nullptr) << diagnostic;
    ASSERT_TRUE(scene3d_particles_view(candidate, stage.emitter, &replayed));
    EXPECT_EQ(replayed.live, 0u);
    EXPECT_EQ(replayed.killed, 1u);
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &replayed));
    EXPECT_EQ(replayed.time, live.time);
    EXPECT_EQ(replayed.live, live.live);
    scene3d_particles_destroy(candidate);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionRejectsGpuAndInvalidDescriptionsWithoutReplacingLiveStorage) {
    auto stage = particle_collision_stage();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    auto *owner = scene3d_particles(root);
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &before));
    const char *fields[] = {"radius",          "skin",           "friction",   "restitution",    "max-impacts",
                            "cast-iterations", "event-capacity", "membership", "initial-overlap"};
    const char *values[] = {"0", "1", "2", "-1", "0", "129", "0", "4294967296", "guess-normal"};
    const char *repaired[] = {".05", ".001", "0", "1", "4", "128", "256", "4294967295", "kill"};
    for (unsigned i = 0; i < 9; i++) {
        attr(stage.collision, fields[i], values[i]);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &after));
        EXPECT_EQ(after.matrices, before.matrices);
        EXPECT_EQ(after.time, before.time);
        attr(stage.collision, fields[i], repaired[i]);
    }
    attr(stage.emitter, "backend", "gpu");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    attr(stage.emitter, "backend", "cpu");
    attr(stage.emitter, "rate", "10");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &after));
    EXPECT_EQ(after.matrices, before.matrices);
    EXPECT_EQ(after.time, before.time);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionUsesInlineSphereCastsOnMeshAndHeightfieldGeometry) {
    auto stage = particle_collision_stage();
    attr(stage.body, "position", "0 0 0");
    attr(stage.collider, "shape", "mesh");
    attr(stage.collider, "vertices", "-10 0 -10 -10 0 10 10 0 10 10 0 -10");
    attr(stage.collider, "indices", "0 1 2 0 2 3");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    auto *owner = scene3d_particles(root);
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(owner, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, .101, 1e-4);
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    EXPECT_GT(view.collision_triangles, 0u);
    ASSERT_TRUE(stage.collider->remove_attribute("vertices"));
    ASSERT_TRUE(stage.collider->remove_attribute("indices"));
    mutated();
    attr(stage.body, "position", "-10 0 -10");
    attr(stage.collider, "shape", "heightfield");
    attr(stage.collider, "rows", "2");
    attr(stage.collider, "columns", "2");
    attr(stage.collider, "cell-size", "20 20");
    attr(stage.collider, "heights", "0 0 0 0");
    ASSERT_TRUE(scene3d_seek(root, 2)) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, .101, 1e-4);
    pixel(snapshot(), 64, 46, 255, 0, 0);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionGeometryWorkFailureKeepsTheLastCompleteParticleStep) {
    auto stage = particle_collision_stage();
    attr(stage.emitter, "velocity", "0 0 0");
    attr(stage.emitter, "capacity", "16384");
    attr(stage.emitter, "burst", "0");
    attr(stage.emitter, "rate", "40960");
    for (unsigned i = 0; i < 4; i++) {
        auto *extra = element("collider", stage.body);
        char id[32];
        snprintf(id, sizeof(id), "work-shape-%u", i);
        attr(extra, "id", id);
        attr(extra, "shape", "box");
        attr(extra, "size", "1 1 1");
        attr(extra, "position", "100 0 0");
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &before));
    ASSERT_EQ(before.live, 12288u);
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &after));
    EXPECT_EQ(after.time, before.time);
    EXPECT_EQ(after.sequence, before.sequence);
    EXPECT_EQ(after.collision_work, before.collision_work);
    EXPECT_EQ(after.live, before.live);
    EXPECT_NE(strstr(scene3d_particles_diagnostic(owner), "query work"), nullptr);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionImpactFailureIsAtomicAndKilledBirthsDoNotOccupyCapacity) {
    auto stage = particle_collision_stage();
    attr(stage.emitter, "velocity", "100 0 0");
    attr(stage.collision, "max-impacts", "1");
    for (const char *position : {"-.5 1.5 0", ".5 1.5 0"}) {
        auto *wall = element("collider", stage.body);
        attr(wall, "id", position[0] == '-' ? "left" : "right");
        attr(wall, "shape", "box");
        attr(wall, "size", ".01 10 10");
        attr(wall, "position", position);
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    EXPECT_EQ(view.time, .1);
    EXPECT_EQ(view.pending_events, 0u);
    EXPECT_EQ(view.collisions, 0u);
    EXPECT_NE(strstr(scene3d_particles_diagnostic(owner), "impact budget"), nullptr);
    attr(stage.emitter, "position", "0 .01 0");
    attr(stage.emitter, "velocity", "0 0 0");
    attr(stage.emitter, "capacity", "1");
    attr(stage.emitter, "burst", "4");
    attr(stage.emitter, "overflow", "error");
    ASSERT_TRUE(scene3d_seek(root, 0));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    EXPECT_EQ(view.spawned, 4u);
    EXPECT_EQ(view.live, 0u);
    EXPECT_EQ(view.killed, 4u);
    EXPECT_EQ(view.pending_events, 4u);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionKeepsLegacyPhysicsSteppingOnTheSharedCoordinator) {
    auto stage = particle_collision_stage();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    PhysicsState state;
    PhysicsError error = {};
    ASSERT_TRUE(scene3d_physics_advance(scene3d_physics(root), 2, &state, &error))
        << (error.message ? error.message : "");
    EXPECT_EQ(state.tick, 2u);
    Scene3dRuntimeStats clock;
    ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root), &clock));
    EXPECT_EQ(clock.ticks, 2u);
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.y, .101, 1e-4);
}

TEST_F(Scene3dTest, ParticlesBridgeCollisionCopiesAndAcknowledgesNativeContactPackets) {
    ParticleBridgeCommand commands[] = {
        {"configureParticleCollision();particleRequest('step',2)", "particleResult.faulted===false"},
        {"readParticleContacts()", "particleContacts.emitters[0].pending===1n&&particleContacts.emitters[0].events[0]."
                                   "tick===2n&&particleContacts.emitters[0].events[0].velocity_after[1]===20"},
        {"globalThis.savedParticleContacts=particleContacts;particleContacts.emitters[0].events[0].normal[1]=99;"
         "readParticleContacts()",
         "savedParticleContacts.emitters[0].events[0].normal[1]===99&&particleContacts.emitters[0].events[0].normal[1]="
         "==1"},
        {"ackParticleContacts()", "particleContactAck.acknowledged===1n&&particleContactAck.pending===0n"},
        {"readParticleContacts()",
         "particleContacts.emitters[0].pending===0n&&particleContacts.emitters[0].events.length===0"},
        {"particleRequest('seek',.2)", "particleResult.tick===2"},
        {"readParticleContacts()", "particleContacts.emitters[0].pending===0n"}};
    check_particle_commands(commands, sizeof(commands) / sizeof(commands[0]));
}

TEST_F(Scene3dTest, ParticlesBridgeWorldCpuCopiesWorldCoordinatesAcrossMovementAndSeek) {
    check_particle_world_bridge(false);
}
TEST_F(Scene3dTest, ParticlesBridgeWorldGpuCopiesWorldCoordinatesAcrossMovementAndSeek) {
    check_particle_world_bridge(true);
}

TEST_F(Scene3dTest, ParticlesCpuSceneCollisionRejectsCandidatesAfterTheirQueryWorldChanges) {
    auto stage = particle_collision_stage();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    char diagnostic[256] = {};
    auto *candidate = scene3d_particles_replay(owner, 2, .1, diagnostic, sizeof(diagnostic));
    ASSERT_NE(candidate, nullptr) << diagnostic;
    EXPECT_TRUE(scene3d_particles_replay_current(owner, candidate));
    auto *physics = scene3d_physics(root);
    PhysicsState state;
    PhysicsError error = {};
    ASSERT_TRUE(scene3d_physics_advance(physics, 0, &state, &error));
    ASSERT_EQ(state.body_count, 1u);
    PhysicsCommand teleport = {};
    teleport.kind = PHYSICS_TELEPORT;
    teleport.body = state.bodies[0].id;
    teleport.pose = state.bodies[0].pose;
    teleport.pose.position.y += 10;
    ASSERT_TRUE(scene3d_physics_apply(physics, &teleport, 1, &error));
    EXPECT_FALSE(scene3d_particles_replay_current(owner, candidate));
    EXPECT_FALSE(scene3d_particles_adopt(owner, candidate));
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    EXPECT_EQ(view.pending_events, 1u);
    scene3d_particles_destroy(candidate);
}

TEST_F(Scene3dTest, ParticlesCpuWorldBirthsRetainTheirOwnAffineFrames) { check_particle_world_births(false); }
TEST_F(Scene3dTest, ParticlesGpuWorldBirthsRetainTheirOwnAffineFrames) { check_particle_world_births(true); }

TEST_F(Scene3dTest, ParticlesCpuWorldReplaySamplesPrivatePhysicsAndAnimatedFrames) {
    check_particle_world_replay(false);
}
TEST_F(Scene3dTest, ParticlesGpuWorldReplaySamplesPrivatePhysicsAndAnimatedFrames) {
    check_particle_world_replay(true);
}
TEST_F(Scene3dTest, ParticlesCpuWorldMotionEditsKeepContinuityAndSpaceChangesRestart) {
    check_particle_world_motion_edits(false);
}
TEST_F(Scene3dTest, ParticlesGpuWorldMotionEditsKeepContinuityAndSpaceChangesRestart) {
    check_particle_world_motion_edits(true);
}
TEST_F(Scene3dTest, ParticlesCpuWorldFramesFollowEquivalentTemplates) { check_particle_template(false, TEMPLATE_WORLD); }
TEST_F(Scene3dTest, ParticlesGpuWorldFramesFollowEquivalentTemplates) { check_particle_template(true, TEMPLATE_WORLD); }

TEST_F(Scene3dTest, ParticlesCpuWorldCollisionIgnoresLaterEmitterMovement) {
    auto stage = particle_collision_stage();
    attr(stage.emitter, "space", "world");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    attr(stage.emitter, "position", "5 1 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root), stage.emitter, 0, &sample));
    EXPECT_NEAR(sample.position.x, 0, 1e-12);
    // world center .05 at impact, plus skin .001 and .0525 seconds of reflected travel.
    EXPECT_NEAR(sample.position.y, 1.101, 1e-4);
    EXPECT_NEAR(sample.velocity.y, 20, 1e-5);
    pixel(snapshot(), 64, 46, 255, 0, 0);
}

TEST_F(Scene3dTest, ParticlesWorldInvalidFramesRejectAllEmittersBeforePublishing) {
    particle_clock();
    auto *first = particle_world_emitter(true);
    auto *parent = element("group", root);
    auto *second = particle_emitter("peer", "point", parent);
    attr(second, "space", "world");
    attr(first, "velocity", "1 0 0");
    ASSERT_NE(snapshot(), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    Scene3dEmitterView before, after;
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_particles_view(owner, first, &before));
    attr(parent, "scale", "0 1 1");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, first, &after));
    EXPECT_EQ(after.time, before.time);
    EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(owner, first, 0, &sample));
    EXPECT_NEAR(sample.position.x, .1, 1e-6);
}

TEST_F(Scene3dTest, ParticlesCpuWorldMirroredBirthsKeepBatchWindingExplicit) { check_particle_world_winding(false); }
TEST_F(Scene3dTest, ParticlesGpuWorldMirroredBirthsKeepBatchWindingExplicit) { check_particle_world_winding(true); }

TEST_F(Scene3dTest, ParticlesCpuWorldGeometryBasisOverflowRejectsBeforePublishing) {
    particle_clock();
    auto *emitter = particle_world_emitter(false);
    attr(emitter, "scale", "1e30 1 1");
    attr(emitter, "size", "1e6");
    auto *curve = element("particle-size-curve", emitter);
    attr(curve, "times", "0 1");
    attr(curve, "values", "1e6 1e6");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
    EXPECT_EQ(view.live, 0u);
    EXPECT_EQ(view.sequence, 0u);
}

TEST_F(Scene3dTest, ParticlesWorldShapesPreserveDeviceKeysAffineShearAndConservativeBounds) {
    particle_clock();
    const char *shapes[] = {"point", "box", "sphere", "cone", "mesh"};
    particle_surface_geometry();
    auto *parent = element("group", root);
    attr(parent, "position", ".5 -.75 .25");
    attr(parent, "rotation", ".4 .2 .6");
    attr(parent, "scale", "2 3 4");
    Scene3dMatrix frame = scene3d_multiply(scene3d_transform({.5, -.75, .25}, {.4, .2, .6}, {2, 3, 4}),
                                           scene3d_transform({}, {.7, .5, .3}, {1, 1, 1}));
    DomElement *emitters[5][3];
    for (unsigned shape = 0; shape < 5; shape++) {
        for (unsigned variant = 0; variant < 3; variant++) {
            char id[32];
            snprintf(id, sizeof(id), "shape-%u-%u", shape, variant);
            auto *emitter = emitters[shape][variant] = particle_emitter(id, shapes[shape], variant ? parent : root);
            attr(emitter, "backend", variant == 2 ? "gpu" : "cpu");
            attr(emitter, "space", variant ? "world" : "local");
            if (variant)
                attr(emitter, "rotation", ".7 .5 .3");
            attr(emitter, "capacity", "64");
            attr(emitter, "burst", "64");
            attr(emitter, "velocity", "1 2 3");
            attr(emitter, "spread", "2");
            attr(emitter, "radius", ".75");
            attr(emitter, "extent", "1 2 3");
            attr(emitter, "angle", "70");
            attr(emitter, "speed", "3");
            if (shape == 4) {
                attr(emitter, "surface", "emission-surface");
                attr(emitter, "normal-speed", "2");
            }
        }
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 5));
    for (unsigned shape = 0; shape < 5; shape++) {
        Scene3dEmitterView bounds;
        ASSERT_TRUE(scene3d_particles_view(owner, emitters[shape][2], &bounds));
        EXPECT_EQ(bounds.gpu_readbacks, 0u);
        Scene3dParticleSample values[3][64];
        for (unsigned variant = 0; variant < 3; variant++)
            ASSERT_TRUE(scene3d_particles_samples(owner, emitters[shape][variant], 0, 64, values[variant]));
        for (unsigned i = 0; i < 64; i++) {
            auto position = scene3d_point(frame, values[0][i].position);
            auto velocity = scene3d_point(frame, values[0][i].velocity, 0);
            for (unsigned variant = 1; variant < 3; variant++) {
                const auto &sample = values[variant][i];
                EXPECT_EQ(sample.sequence, values[0][i].sequence);
                EXPECT_NEAR(sample.position.x, position.x, 2e-5);
                EXPECT_NEAR(sample.position.y, position.y, 2e-5);
                EXPECT_NEAR(sample.position.z, position.z, 2e-5);
                EXPECT_NEAR(sample.velocity.x, velocity.x, 2e-5);
                EXPECT_NEAR(sample.velocity.y, velocity.y, 2e-5);
                EXPECT_NEAR(sample.velocity.z, velocity.z, 2e-5);
            }
            auto p = values[2][i].position;
            EXPECT_GE(p.x, bounds.lo.x);
            EXPECT_GE(p.y, bounds.lo.y);
            EXPECT_GE(p.z, bounds.lo.z);
            EXPECT_LE(p.x, bounds.hi.x);
            EXPECT_LE(p.y, bounds.hi.y);
            EXPECT_LE(p.z, bounds.hi.z);
        }
    }
}

TEST_F(Scene3dTest, ParticlesCpuSurfaceBirthsFollowTriangleAreasAndFaceNormals) {
    check_particle_surface_births(false);
}
TEST_F(Scene3dTest, ParticlesGpuSurfaceBirthsFollowTriangleAreasAndFaceNormals) { check_particle_surface_births(true); }

TEST_F(Scene3dTest, ParticlesCpuSurfaceVersionsRetainOldBirthsAndReplayCurrentAuthoredGeometry) {
    check_particle_surface_versions(false);
}
TEST_F(Scene3dTest, ParticlesGpuSurfaceVersionsRetainOldBirthsAndReplayCurrentAuthoredGeometry) {
    check_particle_surface_versions(true);
}
TEST_F(Scene3dTest, ParticlesCpuSurfaceVersionsRejectExhaustionAndRetireUnreferencedTables) {
    check_particle_surface_version_budget(false);
}
TEST_F(Scene3dTest, ParticlesGpuSurfaceVersionsRejectExhaustionAndRetireUnreferencedTables) {
    check_particle_surface_version_budget(true);
}

TEST_F(Scene3dTest, ParticlesSurfaceReplayRejectsUnadmittedGeometryChanges) {
    particle_clock();
    auto *geometry = particle_surface_geometry();
    auto *emitter = particle_surface_emitter(true);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    char diagnostic[256] = {};
    auto *candidate = scene3d_particles_replay(owner, 2, .1, diagnostic, sizeof(diagnostic));
    ASSERT_NE(candidate, nullptr);
    EXPECT_TRUE(scene3d_particles_replay_current(owner, candidate));
    particle_surface_offset(geometry, 10);
    EXPECT_FALSE(scene3d_particles_replay_current(owner, candidate));
    EXPECT_FALSE(scene3d_particles_adopt(owner, candidate));
    scene3d_particles_destroy(candidate);
    candidate = scene3d_particles_replay(owner, 2, .1, diagnostic, sizeof(diagnostic));
    EXPECT_EQ(candidate, nullptr);
    scene3d_particles_destroy(candidate);
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.live, 1u);
}

TEST_F(Scene3dTest, ParticlesSurfaceInvalidEditsPreserveLiveTablesAndDeviceState) {
    particle_clock();
    auto *geometry = particle_surface_geometry();
    auto *emitter = particle_surface_emitter(true);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &before));
    struct Invalid {
        bool source;
        const char *key, *value;
    } cases[] = {{false, "surface", "missing"},
                 {false, "surface", "surface-sparks"},
                 {true, "indices", "0 1 99"},
                 {true, "positions", "0 0 0 1 0 0 2 0 0 3 0 0 4 0 0 5 0 0"},
                 {true, "morph-positions", "0 0 0 1 0 0 0 1 0 0 0 0 1 0 0 0 1 0"},
                 {true, "positions", "0 0 0 1 0 0 0 1 0 2 0 0 2.000001 0 0 2 .000001 0"},
                 {false, "normal-speed", "nan"},
                 {false, "normal-speed", "1000001"}};
    for (const auto &invalid : cases) {
        SCOPED_TRACE(invalid.key);
        particle_surface_offset(geometry, 0);
        attr(geometry, "indices", "0 1 2 3 4 5");
        attr(geometry, "morph-positions", "");
        attr(emitter, "surface", "emission-surface");
        attr(emitter, "normal-speed", "0");
        attr(invalid.source ? geometry : emitter, invalid.key, invalid.value);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        ASSERT_TRUE(scene3d_particles_view(owner, emitter, &after));
        EXPECT_EQ(after.time, before.time);
        EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
        EXPECT_EQ(after.surface_versions, before.surface_versions);
        EXPECT_EQ(after.surface_bytes, before.surface_bytes);
    }
}

TEST_F(Scene3dTest, ParticlesSurfaceSceneBudgetRejectsAdditionalTablesWithoutReplacingOwners) {
    particle_clock();
    auto *geometry = particle_surface_geometry();
    particle_surface_repeated_faces(geometry);
    for (unsigned i = 0; i < 16; i++) {
        char id[32];
        snprintf(id, sizeof(id), "surface-%u", i);
        auto *emitter = particle_emitter(id, "mesh");
        attr(emitter, "surface", "emission-surface");
        attr(emitter, "capacity", "1");
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    auto generation = scene3d_particles_generation(owner);
    auto *extra = particle_emitter("extra", "mesh");
    attr(extra, "surface", "emission-surface");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    EXPECT_EQ(scene3d_particles(root), owner);
    EXPECT_EQ(scene3d_particles_generation(owner), generation);
    ASSERT_TRUE(root->remove_child(extra));
    mutated();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
}

TEST_F(Scene3dTest, ParticlesGpuSurfaceMaximumTableUsesAllFaceSearchBitsAndWindingNormals) {
    particle_clock();
    auto *geometry = particle_surface_geometry();
    particle_surface_repeated_faces(geometry, true);
    auto *emitter = particle_surface_emitter(true);
    attr(emitter, "normal-speed", "2");
    attr(emitter, "capacity", "64");
    attr(emitter, "burst", "64");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dParticleSample samples[64];
    ASSERT_TRUE(scene3d_particles_samples(owner, emitter, 0, 64, samples));
    for (const auto &sample : samples) {
        double selector = math_splitmix64_unit(procgen_key_step(procgen_key_at(UINT64_MAX, sample.sequence), 6, 1));
        unsigned face = (unsigned)(selector * 4096);
        EXPECT_FLOAT_EQ(sample.velocity.z, face % 2 ? -2 : 2);
        EXPECT_GE(sample.position.x, 0);
        EXPECT_GE(sample.position.y, 0);
        EXPECT_LE(sample.position.x + sample.position.y, 1 + 1e-6);
    }
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.surface_triangles, 4096u);
    EXPECT_EQ(view.surface_versions, 1u);
    EXPECT_EQ(view.gpu_bytes, 2097152u + 64u * SCENE3D_PARTICLE_GPU_SLOT_BYTES);
}

TEST_F(Scene3dTest, ParticlesSurfaceIntakeSharesPrimitiveAndNonindexedGeometryWithDegenerateFiltering) {
    particle_clock();
    auto *geometry = particle_surface_geometry();
    auto *emitter = particle_surface_emitter(false);
    attr(emitter, "normal-speed", "-2");
    attr(geometry, "indices", "");
    attr(geometry, "positions", "0 0 0 0 0 0 0 0 0 0 0 0 1 0 0 0 1 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.surface_triangles, 1u);
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    EXPECT_FLOAT_EQ(sample.velocity.z, -2);
    attr(geometry, "type", "box");
    attr(geometry, "size", "2 4 6");
    attr(emitter, "rate", "10");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.surface_triangles, 13u);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 1, &sample));
    EXPECT_LE(fabs(sample.position.x), 1);
    EXPECT_LE(fabs(sample.position.y), 2);
    EXPECT_LE(fabs(sample.position.z), 3);
    EXPECT_TRUE(fabs(sample.position.x) == 1 || fabs(sample.position.y) == 2 || fabs(sample.position.z) == 3);
}

TEST_F(Scene3dTest, ParticlesBridgeSurfaceCpuRetainsCopiedGeometryVersionsAcrossEditsAndSeek) {
    check_particle_surface_bridge(false);
}
TEST_F(Scene3dTest, ParticlesBridgeSurfaceGpuRetainsCopiedGeometryVersionsAcrossEditsAndSeek) {
    check_particle_surface_bridge(true);
}

TEST_F(Scene3dTest, ParticlesCpuSurfaceTablesFollowEquivalentTemplates) { check_particle_template(false, TEMPLATE_SURFACE); }
TEST_F(Scene3dTest, ParticlesGpuSurfaceTablesFollowEquivalentTemplates) { check_particle_template(true, TEMPLATE_SURFACE); }

TEST_F(Scene3dTest, ParticlesGpuSurfaceToPointEditsRetainOldRecipesUntilExpiry) {
    particle_clock();
    particle_surface_geometry();
    auto *emitter = particle_surface_emitter(true);
    attr(emitter, "lifetime", ".15");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dParticleSample first, retained, point;
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &first));
    attr(emitter, "shape", "point");
    ASSERT_TRUE(emitter->remove_attribute("surface"));
    mutated();
    attr(emitter, "lifetime", "2");
    attr(emitter, "rate", "10");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &retained));
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 1, &point));
    EXPECT_FLOAT_EQ(retained.position.x, first.position.x);
    EXPECT_FLOAT_EQ(retained.position.y, first.position.y);
    EXPECT_FLOAT_EQ(point.position.x, 0);
    EXPECT_FLOAT_EQ(point.position.y, 0);
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.surface_versions, 1u);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.surface_versions, 0u);
    EXPECT_EQ(view.surface_triangles, 0u);
    EXPECT_EQ(view.surface_bytes, 0u);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &point));
    EXPECT_FLOAT_EQ(point.position.x, 0);
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.gpu_bytes, 8u * SCENE3D_PARTICLE_GPU_SLOT_BYTES);
}

TEST_F(Scene3dTest, ParticlesGpuNativeDescriptionAdmitsAndDrawsWithoutCpuMatrices) {
    particle_clock();
    auto *emitter = particle_emitter();
    attr(emitter, "backend", "gpu");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root), emitter, &view));
    EXPECT_EQ(view.matrices, nullptr);
    EXPECT_EQ(view.live, 1u);
    pixel(snapshot(), 64, 64, 255, 0, 0);
}

TEST_F(Scene3dTest, ParticlesGpuSeededShapesMatchCpuKeyedBirthsAndKeepIndependentSlots) {
    particle_clock();
    const char *shapes[] = {"point", "box", "sphere", "cone"};
    DomElement *emitters[4][2];
    for (unsigned shape = 0; shape < 4; shape++) {
        for (unsigned backend = 0; backend < 2; backend++) {
            char id[32];
            snprintf(id, sizeof(id), "%s-%u", shapes[shape], backend);
            auto *emitter = emitters[shape][backend] = particle_emitter(id, shapes[shape]);
            attr(emitter, "backend", backend ? "gpu" : "cpu");
            attr(emitter, "capacity", "512");
            attr(emitter, "burst", "512");
            attr(emitter, "extent", "2 4 6");
            attr(emitter, "radius", "2");
            attr(emitter, "angle", "60");
            attr(emitter, "speed", "3");
            attr(emitter, "spread", "1");
            attr(emitter, "velocity", "1 2 3");
        }
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    for (unsigned shape = 0; shape < 4; shape++) {
        for (unsigned first = 0; first < 512; first += 64) {
            Scene3dParticleSample cpu[64], gpu[64];
            ASSERT_TRUE(scene3d_particles_samples(owner, emitters[shape][0], first, 64, cpu));
            ASSERT_TRUE(scene3d_particles_samples(owner, emitters[shape][1], first, 64, gpu));
            for (unsigned i = 0; i < 64; i++) {
                SCOPED_TRACE(first + i);
                EXPECT_EQ(gpu[i].sequence, cpu[i].sequence);
                EXPECT_EQ(gpu[i].age, 0);
                EXPECT_FLOAT_EQ(gpu[i].size, cpu[i].size);
                const float a[] = {cpu[i].position.x, cpu[i].position.y, cpu[i].position.z,
                                   cpu[i].velocity.x, cpu[i].velocity.y, cpu[i].velocity.z};
                const float b[] = {gpu[i].position.x, gpu[i].position.y, gpu[i].position.z,
                                   gpu[i].velocity.x, gpu[i].velocity.y, gpu[i].velocity.z};
                // device random draws retain the top 24 bits of the same native SplitMix64 key.
                for (unsigned c = 0; c < 6; c++)
                    EXPECT_NEAR(a[c], b[c], 3e-5);
            }
        }
    }
    Scene3dParticleSample samples[65];
    EXPECT_FALSE(scene3d_particles_samples(owner, emitters[0][1], 0, 65, samples));
    EXPECT_FALSE(scene3d_particles_samples(owner, emitters[0][1], 500, 64, samples));
}

TEST_F(Scene3dTest, ParticlesGpuMotionCurvesAndLifetimeMatchCpuAcrossDragProfiles) {
    particle_clock();
    const char *drags[] = {"0", "1e-12", "2"};
    DomElement *emitters[3][2];
    for (unsigned drag = 0; drag < 3; drag++) {
        for (unsigned backend = 0; backend < 2; backend++) {
            char id[32];
            snprintf(id, sizeof(id), "motion-%u-%u", drag, backend);
            auto *emitter = emitters[drag][backend] = particle_emitter(id);
            attr(emitter, "backend", backend ? "gpu" : "cpu");
            attr(emitter, "velocity", "1 2 3");
            attr(emitter, "gravity", "0 -10 0");
            attr(emitter, "drag", drags[drag]);
            attr(emitter, "lifetime", "1");
            auto *curve = element("particle-size-curve", emitter);
            attr(curve, "times", "0 .5 1");
            attr(curve, "values", "2 1 0");
        }
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    auto *owner = scene3d_particles(root);
    auto *runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 8));
    for (unsigned drag = 0; drag < 3; drag++) {
        Scene3dParticleSample cpu, gpu;
        ASSERT_TRUE(scene3d_particles_sample(owner, emitters[drag][0], 0, &cpu));
        ASSERT_TRUE(scene3d_particles_sample(owner, emitters[drag][1], 0, &gpu));
        EXPECT_EQ(gpu.age, cpu.age);
        EXPECT_NEAR(gpu.position.x, cpu.position.x, 2e-6);
        EXPECT_NEAR(gpu.position.y, cpu.position.y, 2e-6);
        EXPECT_NEAR(gpu.position.z, cpu.position.z, 2e-6);
        EXPECT_NEAR(gpu.velocity.y, cpu.velocity.y, 2e-6);
        EXPECT_NEAR(gpu.size, cpu.size, 1e-6);
    }
    ASSERT_TRUE(scene3d_runtime_step(runtime, 3));
    for (unsigned drag = 0; drag < 3; drag++) {
        Scene3dEmitterView view;
        ASSERT_TRUE(scene3d_particles_view(owner, emitters[drag][1], &view));
        EXPECT_EQ(view.live, 0u);
        EXPECT_EQ(view.count, 0u);
    }
}

TEST_F(Scene3dTest, ParticlesGpuRetainResourcesAndRecoverDevicePosesWithoutTickReadbacks) {
    particle_clock();
    auto *emitter = particle_emitter();
    attr(emitter, "backend", "gpu");
    attr(emitter, "velocity", "1 0 0");
    pixel(snapshot(), 64, 64, 0, 0, 0, 0);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    pixel(snapshot(), 64, 64, 255, 0, 0);
    auto *owner = scene3d_particles(root);
    Scene3dStats before, after;
    Scene3dEmitterView initial, view;
    ASSERT_TRUE(scene3d_stats(root, &before));
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &initial));
    for (unsigned i = 0; i < 4; i++) {
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        ASSERT_NE(snapshot(), nullptr) << scene3d_diagnostic(root);
    }
    pixel(snapshot(), 64, 64, 0, 0, 0, 0);
    pixel(snapshot(), 70, 64, 255, 0, 0);
    ASSERT_TRUE(scene3d_stats(root, &after));
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.matrices, nullptr);
    EXPECT_EQ(view.gpu_readbacks, 0u);
    EXPECT_EQ(view.gpu_passes - initial.gpu_passes, 8u);
    EXPECT_EQ(before.graphics.resources, after.graphics.resources);
    EXPECT_EQ(before.graphics.allocated_bytes, after.graphics.allocated_bytes);
    EXPECT_EQ(before.projection_generation, after.projection_generation);
    Scene3dParticleSample sample, recovered;
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &sample));
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &view));
    EXPECT_EQ(view.gpu_readbacks, 2u);
    scene3d_context_lost(root);
    pixel(snapshot(), 70, 64, 255, 0, 0);
    Scene3dEmitterView recovery;
    ASSERT_TRUE(scene3d_particles_view(owner, emitter, &recovery));
    EXPECT_EQ(recovery.gpu_recoveries, 1u);
    EXPECT_EQ(recovery.gpu_readbacks, view.gpu_readbacks);
    EXPECT_EQ(recovery.time, view.time);
    EXPECT_EQ(recovery.sequence, view.sequence);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
    EXPECT_FLOAT_EQ(recovered.position.x, sample.position.x);
    ASSERT_TRUE(scene3d_seek(root, 5)) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitter, 0, &recovered));
    EXPECT_FLOAT_EQ(recovered.position.x, sample.position.x);
    pixel(snapshot(), 70, 64, 255, 0, 0);
}

TEST_F(Scene3dTest, ParticlesGpuPrivateReplaysRecoverWithTheirGraphicsOwner) {
    particle_clock();
    auto *emitter = particle_emitter();
    attr(emitter, "backend", "gpu");
    attr(emitter, "velocity", "1 0 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 3));
    char diagnostic[256] = {};
    auto *candidate = scene3d_particles_replay(owner, 3, .1, diagnostic, sizeof(diagnostic));
    ASSERT_NE(candidate, nullptr) << diagnostic;
    Scene3dEmitterView before, recovered;
    ASSERT_TRUE(scene3d_particles_view(candidate, emitter, &before));
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_view(candidate, emitter, &recovered));
    ASSERT_NE(recovered.gpu_positions.id, before.gpu_positions.id);
    EXPECT_EQ(recovered.gpu_recoveries, 1u);
    EXPECT_EQ(recovered.time, before.time);
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(candidate, emitter, 0, &sample));
    EXPECT_NEAR(sample.position.x, .2, 1e-6);
    scene3d_particles_destroy(candidate);
}

TEST_F(Scene3dTest, ParticlesGpuRetirePrivateContextBorrowersBeforeTheirSceneOwner) {
    check_particle_owner_retirement(false);
}
TEST_F(Scene3dTest, ParticlesGpuSurfaceReferencesOutliveTheirRetiredSceneOwner) {
    check_particle_owner_retirement(true);
}

TEST_F(Scene3dTest, ParticlesGpuMotionEditsCheckpointContinuityAndRecovery) {
    particle_clock();
    DomElement *emitters[2];
    for (unsigned backend = 0; backend < 2; backend++) {
        auto *emitter = emitters[backend] = particle_emitter(backend ? "gpu" : "cpu");
        attr(emitter, "backend", backend ? "gpu" : "cpu");
        attr(emitter, "velocity", "1 2 0");
        attr(emitter, "gravity", "0 -10 0");
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 4));
    Scene3dParticleSample before, changed, cpu, recovered;
    ASSERT_TRUE(scene3d_particles_sample(owner, emitters[1], 0, &before));
    for (auto *emitter : emitters) {
        attr(emitter, "gravity", "0 4 0");
        attr(emitter, "drag", "2");
    }
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitters[1], 0, &changed));
    EXPECT_FLOAT_EQ(changed.position.y, before.position.y);
    EXPECT_FLOAT_EQ(changed.velocity.y, before.velocity.y);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    ASSERT_TRUE(scene3d_particles_sample(owner, emitters[0], 0, &cpu));
    ASSERT_TRUE(scene3d_particles_sample(owner, emitters[1], 0, &changed));
    EXPECT_NEAR(changed.position.x, cpu.position.x, 2e-6);
    EXPECT_NEAR(changed.position.y, cpu.position.y, 2e-6);
    EXPECT_NEAR(changed.velocity.y, cpu.velocity.y, 2e-6);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, emitters[1], 0, &recovered));
    EXPECT_FLOAT_EQ(recovered.position.y, changed.position.y);
    EXPECT_FLOAT_EQ(recovered.velocity.y, changed.velocity.y);
}

TEST_F(Scene3dTest, ParticlesGpuRejectPrivateReplayAndCapacityFailureBeforeLivePublish) {
    particle_clock();
    auto *gpu = particle_emitter("gpu");
    attr(gpu, "backend", "gpu");
    attr(gpu, "velocity", "1 0 0");
    auto *cpu = particle_emitter("cpu");
    attr(cpu, "capacity", "1");
    attr(cpu, "overflow", "error");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    Scene3dEmitterView before, after;
    ASSERT_TRUE(scene3d_particles_view(owner, gpu, &before));
    attr(cpu, "rate", "10");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    char diagnostic[256] = {};
    EXPECT_EQ(scene3d_particles_replay(owner, 2, .1, diagnostic, sizeof(diagnostic)), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, gpu, &after));
    EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
    EXPECT_EQ(after.time, before.time);
    EXPECT_EQ(after.sequence, before.sequence);
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, gpu, &after));
    EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
    EXPECT_EQ(after.gpu_passes, before.gpu_passes);
    EXPECT_EQ(after.time, before.time);
    Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(owner, gpu, 0, &sample));
    EXPECT_FLOAT_EQ(sample.position.x, 0);
}

TEST_F(Scene3dTest, ParticlesGpuDiscardDeviceStagesWhenAPeerExceedsFiniteMotion) {
    particle_clock();
    auto *first = particle_emitter("first");
    auto *second = particle_emitter("second");
    for (auto *emitter : {first, second}) {
        attr(emitter, "backend", "gpu");
        attr(emitter, "lifetime", "10");
    }
    attr(first, "velocity", "1 0 0");
    attr(second, "velocity", "3e38 0 0");
    attr(second, "gravity", "3e38 0 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto *owner = scene3d_particles(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    Scene3dEmitterView before, after;
    Scene3dParticleSample sample, preserved;
    ASSERT_TRUE(scene3d_particles_view(owner, first, &before));
    ASSERT_TRUE(scene3d_particles_sample(owner, first, 0, &sample));
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_particles_view(owner, first, &after));
    EXPECT_EQ(after.time, before.time);
    EXPECT_EQ(after.gpu_positions.id, before.gpu_positions.id);
    EXPECT_EQ(after.gpu_passes, before.gpu_passes + 2);
    ASSERT_TRUE(scene3d_particles_sample(owner, first, 0, &preserved));
    EXPECT_FLOAT_EQ(preserved.position.x, sample.position.x);
    scene3d_context_lost(root);
    ASSERT_TRUE(scene3d_particles_sample(owner, first, 0, &preserved));
    EXPECT_FLOAT_EQ(preserved.position.x, sample.position.x);
}

TEST_F(Scene3dTest, ParticlesGpuMeshShadowsMoveWithDevicePosesAndRefreshConservativeBounds) {
    check_particle_gpu_shadows(false);
}
TEST_F(Scene3dTest, ParticlesGpuWorldMeshShadowsRetainBirthFramesAndWorldBounds) { check_particle_gpu_shadows(true); }

TEST_F(Scene3dTest, OrthographicSizeIsDistanceIndependentAndDepthClipped) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* plane=mesh();
    pixel(snapshot(),40,64,255,0,0);
    attr(plane,"position","0 0 -10");
    pixel(snapshot(),40,64,255,0,0);
    attr(camera,"far","8");
    pixel(snapshot(),40,64,0,0,0,0);
    attr(camera,"view_height","0");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
}

TEST_F(Scene3dTest, AnimationNumericStreamsShareAcrossClipsAndInvalidateEdits) {
    Input* owner=InputManager::create_input(nullptr);MarkBuilder builder(owner);
    const int64_t keys=8192,components=keys*3;
    auto* times=(double*)mem_alloc(keys*sizeof(double),MEM_CAT_RENDER);auto* values=(double*)mem_calloc(components,sizeof(double),MEM_CAT_RENDER);
    ASSERT_NE(times,nullptr);ASSERT_NE(values,nullptr);
    for(int64_t i=0;i<keys;i++) {times[i]=i;values[i*3]=i;}
    Item timeline=builder.createNumericArray(ELEM_FLOAT64,1,&keys,times);
    DomElement* targets[16]={};for(unsigned i=0;i<16;i++) {
        targets[i]=element("group",root);char id[32];snprintf(id,sizeof(id),"animated-%u",i);attr(targets[i],"id",id);
    }
    mesh("plane","#ff0000","basic",targets[0]);DomElement* first=nullptr;
    for(unsigned c=0;c<3;c++) {
        auto* clip=element("animation-clip",root);char id[32];snprintf(id,sizeof(id),"shared-%u",c);attr(clip,"id",id);
        if(!c) attr(clip,"autoplay","true");
        for(unsigned i=0;i<16;i++) {
            char path[48];snprintf(path,sizeof(path),"animated-%u.position",i);
            // distinct source arrays must share the same immutable native stream by content.
            Item data=builder.createNumericArray(ELEM_FLOAT64,1,&components,values);
            auto* track=typed_track(builder,clip,path,timeline,data);ASSERT_NE(track,nullptr);if(!c&&!i) first=track;
        }
    }
    pixel(snapshot(),50,64,255,0,0);auto* state=scene3d_animations(root);ASSERT_NE(state,nullptr);
    auto* initial=scene3d_animation_action(state,"shared-0");auto* other=scene3d_animation_action(state,"shared-2");
    ASSERT_NE(initial,nullptr);ASSERT_NE(other,nullptr);
    EXPECT_EQ(initial->clip.channels[0].track.times,other->clip.channels[15].track.times);
    EXPECT_EQ(initial->clip.channels[0].track.values,other->clip.channels[15].track.values);
    ASSERT_TRUE(scene3d_animation_seek(state,.5));pixel(snapshot(),50,64,0,0,0,0);
    AnimationValue sampled={};ASSERT_TRUE(scene3d_animation_value(state,targets[0],"position",&sampled));EXPECT_DOUBLE_EQ(sampled.numbers[0],.5);
    for(int64_t i=0;i<keys;i++) values[i*3]=2*i;
    Item changed=builder.createNumericArray(ELEM_FLOAT64,1,&components,values);mem_free(times);mem_free(values);
    auto* parent=first->parent->as_element();ASSERT_TRUE(parent->remove_child(first));
    ASSERT_NE(typed_track(builder,parent,"animated-0.position",timeline,changed),nullptr);mutated();
    ASSERT_NE(snapshot(),nullptr);state=scene3d_animations(root);ASSERT_NE(state,nullptr);
    ASSERT_TRUE(scene3d_animation_seek(state,.5));ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_animation_value(state,targets[0],"position",&sampled));EXPECT_DOUBLE_EQ(sampled.numbers[0],1);
    ASSERT_TRUE(scene3d_animation_value(state,targets[1],"position",&sampled));EXPECT_DOUBLE_EQ(sampled.numbers[0],.5);
}

TEST_F(Scene3dTest, GeometrySourceDecodesWideMorphStreamsWithinExplicitBudgets) {
    auto* geometry = element("geometry", root);
    attr(geometry, "type", "buffer");
    attr(geometry, "positions", "0 0 0 1 0 0 0 1 0");
    StrBuf* positions = strbuf_new();
    StrBuf* normals = strbuf_new();
    for (unsigned t = 0; t < 57; t++) for (unsigned c = 0; c < 9; c++) {
        strbuf_append_format(positions, "%s%u", positions->length ? " " : "", t * 9 + c);
        strbuf_append_format(normals, "%s%u", normals->length ? " " : "", t * 9 + c + 1);
    }
    attr(geometry, "morph-positions", positions->str);
    attr(geometry, "morph-normals", normals->str);
    strbuf_free(positions); strbuf_free(normals);
    Pool* pool = pool_create(); ASSERT_NE(pool, nullptr);
    Scene3dGeometrySource decoded = {}; char diagnostic[256] = {};
    EXPECT_FALSE(scene3d_read_geometry(geometry,pool,&decoded,diagnostic,sizeof(diagnostic),3));
    ASSERT_TRUE(scene3d_read_geometry(geometry,pool,&decoded,diagnostic,sizeof(diagnostic),3,18,57)) << diagnostic;
    EXPECT_EQ(decoded.morph_count, 57u);
    EXPECT_FLOAT_EQ(decoded.deformation[2][56 * 9 + 8], 512);
    EXPECT_FLOAT_EQ(decoded.deformation[3][56 * 9 + 8], 513);
    struct Vertex { float position[3], normal[3], retained; } vertices[3] = {};
    for (auto& vertex : vertices) vertex.retained = 42;
    float weights[57] = {}; weights[0] = .5f; weights[56] = -.25f;
    ASSERT_TRUE(scene3d_blend_morph(&decoded,weights,57,vertices,sizeof(Vertex),offsetof(Vertex,position),offsetof(Vertex,normal)));
    EXPECT_FLOAT_EQ(vertices[0].position[0],-126);
    EXPECT_FLOAT_EQ(vertices[0].normal[0],-125.75f);
    EXPECT_FLOAT_EQ(vertices[2].retained,42);
    weights[0] = INFINITY;
    EXPECT_FALSE(scene3d_blend_morph(&decoded,weights,57,vertices,sizeof(Vertex),offsetof(Vertex,position),offsetof(Vertex,normal)));
    EXPECT_FALSE(scene3d_read_geometry(geometry,pool,&decoded,diagnostic,sizeof(diagnostic),3,18,56));
    attr(geometry, "morph-normals", "0 0 0");
    EXPECT_FALSE(scene3d_read_geometry(geometry,pool,&decoded,diagnostic,sizeof(diagnostic),3,18,57));
    pool_destroy(pool);
}

TEST_F(Scene3dTest, WideMorphAnimationBindingSamplesAndRestoresEveryWeight) {
    auto* target = wide_morph_target();
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* action = scene3d_animation_action(state, "wide");
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    AnimationValue result = {};
    ASSERT_TRUE(scene3d_animation_value(state, target, "morph-weights", &result));
    ASSERT_EQ(result.count, 57u);
    ASSERT_NE(result.extended, nullptr);
    for (unsigned i = 0; i < result.count; i++) EXPECT_DOUBLE_EQ(result.extended[i], i * .5);
    ASSERT_TRUE(animation_action_stop(action));
    EXPECT_FALSE(scene3d_animation_value(state, target, "morph-weights", &result));
}

TEST_F(Scene3dTest, AnimationNumericStreamBudgetRejectsUniqueOverflowAndRecovers) {
    Input* owner=InputManager::create_input(nullptr);MarkBuilder builder(owner);
    const int64_t keys=65536,components=keys*3;
    auto* times=(double*)mem_alloc(keys*sizeof(double),MEM_CAT_RENDER);auto* values=(double*)mem_calloc(components,sizeof(double),MEM_CAT_RENDER);
    ASSERT_NE(times,nullptr);ASSERT_NE(values,nullptr);for(int64_t i=0;i<keys;i++) times[i]=i;
    Item timeline=builder.createNumericArray(ELEM_FLOAT64,1,&keys,times);mem_free(times);
    auto* clip=element("animation-clip",root);attr(clip,"id","unique");DomElement* last=nullptr;
    for(unsigned n=0;n<6;n++) {
        auto* target=element("group",root);char id[32],path[48];snprintf(id,sizeof(id),"unique-%u",n);attr(target,"id",id);
        snprintf(path,sizeof(path),"%s.position",id);for(int64_t i=0;i<keys;i++) values[i*3]=n+1;
        Item data=builder.createNumericArray(ELEM_FLOAT64,1,&components,values);
        last=typed_track(builder,clip,path,timeline,data);ASSERT_NE(last,nullptr);
        // 65,536 times + five distinct 196,608-component vectors exactly fill the retained budget.
        if(n==4) ASSERT_NE(snapshot(),nullptr);
    }
    mem_free(values);EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"animation key data quota exceeded"),nullptr);
    ASSERT_TRUE(clip->remove_child(last));mutated();ASSERT_NE(snapshot(),nullptr);
}

TEST_F(Scene3dTest, AnimationCommandsPrepareCurrentSourceBeforePainting) {
    auto* body=mesh();attr(body,"id","controlled");
    auto* clip=element("animation-clip",root);attr(clip,"id","original");attr(clip,"autoplay","true");
    auto* track=element("keyframe-track",clip);attr(track,"path","controlled.position");attr(track,"type","vector");
    attr(track,"times","0 1");attr(track,"values","0 0 0 1 0 0");
    EXPECT_EQ(scene3d_animations(root),nullptr);
    auto* state=scene3d_prepare_animations(root);ASSERT_NE(state,nullptr);ASSERT_TRUE(scene3d_animation_seek(state,.25));
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);uint8_t original[128*128*4];memcpy(original,image->pixels,sizeof(original));
    auto* action=scene3d_animation_action(scene3d_animations(root),"original");ASSERT_NE(action,nullptr);EXPECT_DOUBLE_EQ(action->time,.25);
    attr(clip,"id","replacement");attr(track,"values","0 0 0 -1 0 0");
    state=scene3d_prepare_animations(root);ASSERT_NE(state,nullptr);
    EXPECT_EQ(scene3d_animation_action(state,"original"),nullptr);ASSERT_NE(scene3d_animation_action(state,"replacement"),nullptr);
    ASSERT_TRUE(scene3d_animation_seek(state,.25));image=snapshot();ASSERT_NE(image,nullptr);
    action=scene3d_animation_action(scene3d_animations(root),"replacement");ASSERT_NE(action,nullptr);EXPECT_DOUBLE_EQ(action->time,.25);
    EXPECT_NE(memcmp(image->pixels,original,sizeof(original)),0);
    attr(clip,"id","original");attr(track,"values","0 0 0 1 0 0");
    state=scene3d_prepare_animations(root);ASSERT_NE(state,nullptr);ASSERT_TRUE(scene3d_animation_seek(state,.25));
    image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(image->pixels,original,sizeof(original)),0);
    action=scene3d_animation_action(scene3d_animations(root),"original");ASSERT_NE(action,nullptr);EXPECT_DOUBLE_EQ(action->time,.25);
    Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.runtime.active_services,0u);
}

TEST_F(Scene3dTest, AnimationMaskedReferenceLayersReachPixelsAndSurviveContextRecovery) {
    attr(camera, "type", "orthographic");
    attr(camera, "view_height", "8");
    auto* plane = mesh();
    attr(plane, "id", "layered");
    layer_track("base", "layered.position", "0 0 0 2 0 0");
    auto* overlay = layer_track("overlay", "layered.position", "10 0 0 14 0 0", true, ".5", "10 0 0");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* base = scene3d_animation_action(state, "base");
    auto* additive = scene3d_animation_action(state, "overlay");
    ASSERT_TRUE(animation_action_play(base));
    ASSERT_TRUE(animation_action_play(additive));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    AnimationValue pose = {};
    ASSERT_TRUE(scene3d_animation_value(state, plane, "position", &pose));
    EXPECT_DOUBLE_EQ(pose.numbers[0], 2);
    auto* image = snapshot();
    pixel(image, 96, 64, 255, 0, 0);
    pixel(image, 64, 64, 0, 0, 0, 0);
    uint8_t pixels[128 * 128 * 4];
    memcpy(pixels, image->pixels, sizeof(pixels));
    scene3d_context_lost(root);
    image = snapshot();
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(memcmp(pixels, image->pixels, sizeof(pixels)), 0);
    EXPECT_EQ(scene3d_animations(root), state);
    EXPECT_DOUBLE_EQ(additive->time, .5);
    AnimationChannelBlend disabled = {0, nullptr};
    ASSERT_TRUE(animation_action_set_blend(additive, &disabled, 1));
    ASSERT_TRUE(scene3d_animation_update(state, 0));
    ASSERT_TRUE(scene3d_animation_value(state, plane, "position", &pose));
    EXPECT_DOUBLE_EQ(pose.numbers[0], 1);
    pixel(snapshot(), 80, 64, 255, 0, 0);
    // declaration changes invalidate decoded masks/references and use the existing clip rebuild path.
    attr(overlay, "reference", "12 0 0");
    attr(overlay, "weight", "1");
    state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    base = scene3d_animation_action(state, "base");
    additive = scene3d_animation_action(state, "overlay");
    ASSERT_TRUE(animation_action_play(base));
    ASSERT_TRUE(animation_action_play(additive));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    ASSERT_TRUE(scene3d_animation_value(state, plane, "position", &pose));
    EXPECT_DOUBLE_EQ(pose.numbers[0], 1);
    pixel(snapshot(), 80, 64, 255, 0, 0);
}

TEST_F(Scene3dTest, AnimationLayerDescriptionsRejectInvalidMasksAndReferences) {
    auto* plane = mesh();
    attr(plane, "id", "layered");
    auto* track = layer_track("overlay", "layered.position", "0 0 0 1 0 0", true, ".5", "0 0 0");
    ASSERT_NE(snapshot(), nullptr);
    for (const char* weight : {"-.1", "1.1", "nan", "inf"}) {
        SCOPED_TRACE(weight);
        attr(track, "weight", weight);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        attr(track, "weight", ".5");
        ASSERT_NE(snapshot(), nullptr);
    }
    for (const char* reference : {"0 0", "0 0 0 0", "0 0 nan"}) {
        SCOPED_TRACE(reference);
        attr(track, "reference", reference);
        EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
        attr(track, "reference", "0 0 0");
        ASSERT_NE(snapshot(), nullptr);
    }
    attr(track->parent->as_element(), "additive", "false");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    attr(track->parent->as_element(), "additive", "true");
    ASSERT_NE(snapshot(), nullptr);
}

TEST_F(Scene3dTest, CompatibleAnimationDeclarationEditsKeepPlaybackAndInvalidEditsKeepTheOwner) {
    auto* plane = mesh();
    attr(plane, "id", "retained");
    auto* track = layer_track("retained-motion", "retained.position", "0 0 0 2 0 0");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* action = scene3d_animation_action(state, "retained-motion");
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    ASSERT_TRUE(animation_action_fade(action, 2, false));
    attr(track, "values", "0 0 0 4 0 0");
    auto* prepared = scene3d_prepare_animations(root);
    ASSERT_NE(prepared, nullptr);
    EXPECT_EQ(prepared, state);
    action = scene3d_animation_action(prepared, "retained-motion");
    ASSERT_NE(action, nullptr);
    EXPECT_DOUBLE_EQ(action->time, .5);
    EXPECT_TRUE(action->fade.active);
    AnimationValue value = {};
    ASSERT_TRUE(scene3d_animation_value(prepared, plane, "position", &value));
    EXPECT_DOUBLE_EQ(value.numbers[0], 2);
    attr(track, "values", "0 0 0 nan 0 0");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    ASSERT_EQ(scene3d_animations(root), prepared);
    EXPECT_EQ(scene3d_animation_action(prepared, "retained-motion"), action);
    EXPECT_DOUBLE_EQ(action->time, .5);
    attr(track, "values", "0 0 0 4 0 0");
    ASSERT_EQ(scene3d_prepare_animations(root), prepared);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(prepared, "retained-motion")->time, .5);
}

TEST_F(Scene3dTest, AnimationReconciliationKeepsNativeMasksUntilTheAuthoredSettingChanges) {
    auto* plane = mesh();
    attr(plane, "id", "masked");
    auto* track = layer_track("masked-motion", "masked.position", "10 0 0 14 0 0", true, ".5", "10 0 0");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* action = scene3d_animation_action(state, "masked-motion");
    double reference[] = {11, 0, 0};
    AnimationChannelBlend override = {.25, reference};
    ASSERT_TRUE(animation_action_set_blend(action, &override, 1));
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    AnimationValue value = {};
    ASSERT_TRUE(scene3d_animation_value(state, plane, "position", &value));
    EXPECT_DOUBLE_EQ(value.numbers[0], .25);
    attr(track, "values", "10 0 0 18 0 0");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    ASSERT_TRUE(scene3d_animation_value(state, plane, "position", &value));
    EXPECT_DOUBLE_EQ(value.numbers[0], .75);
    attr(track, "weight", ".75");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    ASSERT_TRUE(scene3d_animation_value(state, plane, "position", &value));
    EXPECT_DOUBLE_EQ(value.numbers[0], 3);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "masked-motion")->time, .5);
    ASSERT_NE(snapshot(), nullptr);
    scene3d_context_lost(root);
    ASSERT_NE(snapshot(), nullptr);
    EXPECT_EQ(scene3d_animations(root), state);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "masked-motion")->time, .5);
}

TEST_F(Scene3dTest, AnimationReconciliationRejectsNonfinitePosesBeforePublication) {
    auto* plane = mesh();
    attr(plane, "id", "guarded");
    auto* track = layer_track("guarded-motion", "guarded.position", "0 0 0 0 0 0", true);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* action = scene3d_animation_action(state, "guarded-motion");
    action->weight = DBL_MAX;
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    attr(track, "values", "10 0 0 10 0 0");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    ASSERT_EQ(scene3d_animations(root), state);
    EXPECT_EQ(scene3d_animation_action(state, "guarded-motion"), action);
    EXPECT_DOUBLE_EQ(action->time, .5);
    AnimationValue value = {};
    ASSERT_TRUE(scene3d_animation_value(state, plane, "position", &value));
    EXPECT_DOUBLE_EQ(value.numbers[0], 0);
    attr(track, "values", "0 0 0 0 0 0");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_DOUBLE_EQ(action->time, .5);
}

TEST_F(Scene3dTest, AnimationReconciliationResumesTheAutomaticDriverAfterSourceRepair) {
    auto* plane = mesh();
    attr(plane, "id", "automatic");
    auto* track = layer_track("automatic-motion", "automatic.position", "0 0 0 2 0 0");
    attr(track->parent->as_element(), "autoplay", "true");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    auto* scheduler = doc.state->animation_scheduler;
    ASSERT_NE(scheduler, nullptr);
    animation_scheduler_tick(scheduler, .2, nullptr);
    auto* action = scene3d_animation_action(state, "automatic-motion");
    ASSERT_NE(action, nullptr);
    double before = action->time;
    EXPECT_GT(before, 0);
    attr(track, "values", "0 0 0 nan 0 0");
    animation_scheduler_tick(scheduler, .3, nullptr);
    EXPECT_EQ(scheduler->count, 0);
    ASSERT_EQ(scene3d_animations(root), state);
    EXPECT_DOUBLE_EQ(action->time, before);
    attr(track, "values", "0 0 0 2 0 0");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_EQ(scene3d_runtime(root), runtime);
    EXPECT_EQ(scheduler->count, 1);
    animation_scheduler_tick(scheduler, .4, nullptr);
    EXPECT_GT(scene3d_animation_action(state, "automatic-motion")->time, before);
    Scene3dRuntimeStats clock = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &clock));
    EXPECT_FALSE(clock.faulted);
}

// a scene first rendered as a still must start its clock when an edit adds an autoplay clip, but a seek keeps
// manual control over clips added later
TEST_F(Scene3dTest, AnimationReconciliationLetsAddedAutoplayClipsClaimTheClockUntilTheHostSeeks) {
    auto* plane = mesh();
    attr(plane, "id", "late");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* track = layer_track("late-motion", "late.position", "0 0 0 2 0 0");
    attr(track->parent->as_element(), "autoplay", "true");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    ASSERT_NE(doc.state, nullptr);
    auto* scheduler = doc.state->animation_scheduler;
    ASSERT_NE(scheduler, nullptr);
    EXPECT_EQ(scheduler->count, 1);
    animation_scheduler_tick(scheduler, .2, nullptr);
    animation_scheduler_tick(scheduler, .4, nullptr);
    ASSERT_NE(scene3d_animation_action(state, "late-motion"), nullptr);
    EXPECT_GT(scene3d_animation_action(state, "late-motion")->time, 0);
    ASSERT_TRUE(scene3d_animation_seek(state, .1));
    auto* later = layer_track("later-motion", "late.scale", "1 1 1 2 2 2");
    attr(later->parent->as_element(), "autoplay", "true");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    double held = scene3d_animation_action(state, "late-motion")->time;
    animation_scheduler_tick(scheduler, .6, nullptr);
    animation_scheduler_tick(scheduler, .8, nullptr);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "late-motion")->time, held);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "later-motion")->time, 0);
}

TEST_F(Scene3dTest, AnimationReconciliationResetsOnlyNewOrIncompatibleClips) {
    auto* a = mesh();
    attr(a, "id", "a");
    auto* b = element("group", root);
    attr(b, "id", "b");
    auto* first = layer_track("first", "a.position", "0 0 0 2 0 0");
    auto* second = layer_track("second", "b.position", "0 0 0 4 0 0");
    attr(first->parent->as_element(), "autoplay", "true");
    attr(second->parent->as_element(), "autoplay", "true");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    ASSERT_TRUE(scene3d_animation_seek(state, .4));
    uint64_t identity = scene3d_animation_action(state, "first")->identity;
    attr(second->parent->as_element(), "duration", "2");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "first")->time, .4);
    EXPECT_EQ(scene3d_animation_action(state, "first")->identity, identity);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "second")->time, 0);
    auto* added = layer_track("added", "b.scale", "1 1 1 2 2 2");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_FALSE(scene3d_animation_action(state, "added")->active);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "first")->time, .4);
    ASSERT_TRUE(scene3d_animation_update(state, .1));
    auto* clip = first->parent->as_element();
    ASSERT_TRUE(root->remove_child(clip));
    ASSERT_TRUE(root->append_child(clip));
    mutated();
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "first")->time, .5);
    EXPECT_EQ(scene3d_animation_action(state, "first")->identity, identity);
    ASSERT_TRUE(root->remove_child(added->parent));
    mutated();
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_EQ(scene3d_animation_action(state, "added"), nullptr);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "first")->time, .5);
}

TEST_F(Scene3dTest, AnimationControllerEditsAreAdmittedBeforeTheTickAndKeepCrossfadeTiming) {
    auto* plane = mesh();
    attr(plane, "id", "controlled");
    auto* idle = layer_track("idle", "controlled.position", "0 0 0 2 0 0");
    layer_track("jump", "controlled.position", "0 0 0 4 0 0");
    auto* controller = element("motion-controller", root);
    attr(controller, "id", "control");
    attr(controller, "state", "idle");
    attr(controller, "fade", ".5");
    for (const char* name : {"idle", "jump"}) {
        auto* state = element("motion-state", controller);
        attr(state, "name", name);
        attr(state, "clip", name);
    }
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .2));
    attr(idle, "values", "0 0 0 4 0 0");
    attr(controller, "state", "jump");
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .1));
    EXPECT_EQ(scene3d_animations(root), state);
    auto* jump = scene3d_animation_action(state, "jump");
    ASSERT_NE(jump, nullptr);
    EXPECT_NEAR(jump->time, .1, 1e-12);
    EXPECT_NEAR(jump->fade.begin, .2, 1e-7);
    EXPECT_NEAR(jump->fade.end, .7, 1e-7);
    AnimationValue value = {};
    ASSERT_TRUE(scene3d_animation_value(state, plane, "position", &value));
    EXPECT_NEAR(value.numbers[0], 1.04, 1e-6);
    Scene3dRuntimeStats before = {}, after = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &before));
    attr(controller, "state", "missing");
    EXPECT_FALSE(scene3d_runtime_advance(runtime, .1));
    ASSERT_EQ(scene3d_animations(root), state);
    EXPECT_EQ(scene3d_animation_action(state, "jump"), jump);
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &after));
    EXPECT_EQ(after.ticks, before.ticks);
    EXPECT_DOUBLE_EQ(after.time, before.time);
    EXPECT_FALSE(after.faulted);
    attr(controller, "state", "jump");
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .1));
    attr(controller, "cue", "1");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "jump")->time, 0);
}

TEST_F(Scene3dTest, RootRotationTurnsTheCapsuleAndRotatesSubsequentTranslation) {
    auto stage = root_motion_stage(false);
    root_turn(stage);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr) << scene3d_diagnostic(root);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 100));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[0], 0, 1e-5);
    EXPECT_NEAR(pose.v[2], -1, 1e-5);
    double x = 0, z = 0;
    for (unsigned tick = 0; tick < 100; tick++) {
        double yaw = acos(-1.0) * tick / 200;
        x += .02 * cos(yaw);
        z -= .02 * sin(yaw);
    }
    EXPECT_NEAR(pose.v[12], x, 1e-5);
    EXPECT_NEAR(pose.v[14], z, 1e-5);
    AnimationValue in_place = {};
    ASSERT_TRUE(scene3d_animation_value(state, stage.hips, "quaternion", &in_place));
    EXPECT_DOUBLE_EQ(in_place.numbers[3], 1);
}

TEST_F(Scene3dTest, RootRotationOnlySourcesAndExtractedBodyTracksKeepSolverOwnership) {
    auto stage = root_motion_stage(false);
    auto* turn = root_turn(stage);
    attr(turn, "path", "walker.quaternion");
    attr(stage.body, "root-motion-source", "walker");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 100));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[0], 0, 1e-5);
    EXPECT_NEAR(pose.v[2], -1, 1e-5);
    EXPECT_NEAR(pose.v[12], 0, 1e-5);
    EXPECT_NEAR(pose.v[14], 0, 1e-5);
}

TEST_F(Scene3dTest, RootRotationTransformsSourceAxesAndUniformScaleIntoWorldTurns) {
    auto stage = root_motion_stage(false);
    attr(stage.track, "values", "0 0 0 0 0 0");
    root_turn(stage, "0 0 0 1 .7071067811865475 0 0 .7071067811865476");
    auto* frame = element("group", stage.body);
    attr(frame, "rotation", "0 0 1.5707963267948966");
    attr(frame, "scale", "2 2 2");
    ASSERT_TRUE(stage.body->remove_child(stage.hips));
    ASSERT_TRUE(frame->append_child(stage.hips));
    mutated();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 100));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[0], 0, 1e-5);
    EXPECT_NEAR(pose.v[2], -1, 1e-5);
    EXPECT_NEAR(pose.v[5], 1, 1e-5);
}

TEST_F(Scene3dTest, RootRotationUsesTheConfiguredCapsuleUpAxis) {
    auto stage = root_motion_stage(false);
    attr(stage.body, "rotation", "1.5707963267948966 0 0");
    attr(stage.body, "root-motion-up", "0 0 1");
    attr(stage.track, "values", "0 0 0 0 0 0");
    root_turn(stage);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 100));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    PhysicsQuat expected = pqmul(peuler({0, 0, acos(-1.0) / 2}), peuler({acos(-1.0) / 2, 0, 0}));
    for (unsigned column = 0; column < 3; column++) {
        PhysicsVec axis = prot(expected, pbase(column));
        for (unsigned row = 0; row < 3; row++) {
            EXPECT_NEAR(pose.v[column * 4 + row], paxis(axis, row), 1e-5);
        }
    }
}

TEST_F(Scene3dTest, RootRotationKeepsTurningWhileTranslationIsBlockedAndReplayUsesAuthoredKeys) {
    auto stage = root_motion_stage();
    auto* turn = root_turn(stage);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    auto* physics = scene3d_physics(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 50));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_LT(pose.v[12], .7);
    EXPECT_GT(pose.v[12], .69);
    EXPECT_NEAR(pose.v[0], sqrt(.5), 1e-5);
    EXPECT_NEAR(pose.v[2], -sqrt(.5), 1e-5);
    attr(turn, "values", "0 0 0 1 0 1 0 0");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_NEAR(scene3d_animation_action(state, "walk")->time, .5, 1e-12);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_NEAR(pose.v[0], cos(46.8 * acos(-1.0) / 180), 1e-5);
    auto identity = scene3d_physics_world_identity(physics);
    ASSERT_TRUE(scene3d_seek(root, 50));
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_NE(scene3d_physics_world_identity(physics), identity);
    EXPECT_NEAR(pose.v[0], 0, 1e-5);
    EXPECT_NEAR(pose.v[2], -1, 1e-5);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_NEAR(pose.v[0], cos(91.8 * acos(-1.0) / 180), 1e-5);
}

TEST_F(Scene3dTest, RootRotationRenderingKeepsTheVisualQuaternionSingleApplied) {
    auto stage = root_motion_stage(false);
    attr(camera, "type", "orthographic");
    attr(camera, "view_height", "4");
    attr(stage.track, "values", "0 0 0 0 0 0");
    root_turn(stage);
    auto* visual = mesh("box", "#ff0000", "basic", stage.hips);
    attr(visual->first_child->as_element(), "size", "2 1 .2");
    pixel(snapshot(), 85, 64, 255, 0, 0);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 50));
    pixel(snapshot(), 85, 64, 255, 0, 0);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 50));
    auto* image = snapshot();
    pixel(image, 85, 64, 0, 0, 0, 0);
    pixel(image, 64, 64, 255, 0, 0);
}

TEST_F(Scene3dTest, RootRotationRejectsOffAxisCapsulePivotsBeforeAdmission) {
    auto stage = root_motion_stage(false);
    root_turn(stage);
    attr(stage.body->first_child->as_element(), "position", ".1 0 0");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root), "axial pivot"), nullptr);
}

TEST_F(Scene3dTest, RootRotationRejectsNonuniformSourceFramesBeforeAdmission) {
    auto stage = root_motion_stage(false);
    root_turn(stage);
    auto* frame = element("group", stage.body);
    attr(frame, "scale", "1 2 1");
    ASSERT_TRUE(stage.body->remove_child(stage.hips));
    ASSERT_TRUE(frame->append_child(stage.hips));
    mutated();
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root), "uniform proper parent frame"), nullptr);
}

TEST_F(Scene3dTest, RootRotationRejectsTiltBeforeAnyBodyTargetOrFeedbackIsCommitted) {
    auto stage = root_motion_stage(false);
    root_turn(stage, "0 0 0 1 .7071067811865475 0 0 .7071067811865476");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto* physics = scene3d_physics(root);
    auto generation = scene3d_physics_generation(physics);
    EXPECT_FALSE(scene3d_runtime_step(scene3d_runtime(root), 1));
    EXPECT_EQ(scene3d_physics_generation(physics), generation);
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_FLOAT_EQ(pose.v[0], 1);
    EXPECT_FLOAT_EQ(pose.v[2], 0);
    EXPECT_FLOAT_EQ(pose.v[12], 0);
}

TEST_F(Scene3dTest, RootMotionTargetsCapsulesAndKeepsClipTimeWhenTheWorldBlocksMotion) {
    auto stage = root_motion_stage();
    auto* body = stage.body;
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr) << scene3d_diagnostic(root);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 10));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), body, &pose));
    EXPECT_NEAR(pose.v[12], .2, 1e-5);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 90));
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), body, &pose));
    EXPECT_GT(pose.v[12], .69);
    EXPECT_LT(pose.v[12], .7);
    EXPECT_NEAR(scene3d_animation_action(state, "walk")->time, 0, 1e-12);
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.ticks, 100u);
}

TEST_F(Scene3dTest, RootMotionTransformsParentAxesAndKeepsVisibleMotionSingleApplied) {
    auto stage = root_motion_stage(false);
    auto* frame = element("group", stage.body);
    attr(frame, "rotation", "0 1.5707963267948966 0");
    attr(frame, "scale", "2 2 2");
    ASSERT_TRUE(stage.body->remove_child(stage.hips));
    ASSERT_TRUE(frame->append_child(stage.hips));
    mutated();
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 10));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[12], 0, 1e-6);
    EXPECT_NEAR(pose.v[14], -.4, 1e-5);
    AnimationValue value = {};
    ASSERT_TRUE(scene3d_animation_value(state, stage.hips, "position", &value));
    EXPECT_DOUBLE_EQ(value.numbers[0], 0);
}

TEST_F(Scene3dTest, RootMotionRenderingUsesTheAchievedBodyPoseWithoutAddingTheRootTrackAgain) {
    auto stage = root_motion_stage(false);
    auto* model = mesh("box", "#ff0000", "basic", stage.hips);
    attr(model->first_child->as_element(), "size", "1 1 1");
    pixel(snapshot(), 78, 64, 0, 0, 0, 0);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 30));
    auto* image = snapshot();
    pixel(image, 78, 64, 255, 0, 0);
    pixel(image, 90, 64, 0, 0, 0, 0);
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .6, 1e-5);
}

TEST_F(Scene3dTest, RootMotionPausedAndExplicitPhysicsBatchesShareOneClockAndResumeWithoutDebt) {
    auto stage = root_motion_stage(false);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_advance(runtime, 1));
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->time, 0);
    EXPECT_FALSE(scene3d_animation_update(state, .1));
    EXPECT_FALSE(scene3d_animation_seek(state, .5));
    PhysicsState result = {};
    PhysicsError error = {};
    ASSERT_TRUE(scene3d_physics_advance(scene3d_physics(root), 10, &result, &error));
    EXPECT_NEAR(scene3d_animation_action(state, "walk")->time, .1, 1e-12);
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.ticks, 10u);
    ASSERT_TRUE(scene3d_runtime_pause(runtime, false));
    ASSERT_TRUE(scene3d_physics_play(scene3d_physics(root), true));
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .02));
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.ticks, 12u);
    EXPECT_NEAR(scene3d_animation_action(state, "walk")->time, .12, 1e-12);
    ASSERT_TRUE(scene3d_physics_play(scene3d_physics(root), false));
    attr(stage.track, "values", "0 0 0 4 0 0");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    ASSERT_TRUE(scene3d_runtime_advance(runtime, 1));
    EXPECT_NEAR(scene3d_animation_action(state, "walk")->time, .12, 1e-12);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .28, 1e-5);
}

TEST_F(Scene3dTest, RootMotionBlockedIntentDoesNotAccumulateAndCompatibleKeysKeepConsumption) {
    auto stage = root_motion_stage();
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 100));
    Scene3dMatrix before = {}, after = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &before));
    attr(stage.wall, "position", "3 0 0");
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &after));
    EXPECT_NEAR(after.v[12] - before.v[12], .02, 1e-5);
    attr(stage.track, "values", "0 0 0 4 0 0");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_NEAR(scene3d_animation_action(state, "walk")->time, .01, 1e-12);
    before = after;
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &after));
    EXPECT_NEAR(after.v[12] - before.v[12], .04, 1e-5);
}

TEST_F(Scene3dTest, RootMotionWorldReplayReconstructsTargetsAndPublishesTheSelectedTick) {
    auto stage = root_motion_stage(false);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 80));
    auto identity = scene3d_physics_world_identity(scene3d_physics(root));
    ASSERT_TRUE(scene3d_seek(root, 20));
    auto* state = scene3d_animations(root);
    ASSERT_NE(state, nullptr);
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .4, 1e-5);
    EXPECT_NEAR(scene3d_animation_action(state, "walk")->time, .2, 1e-12);
    EXPECT_GT(scene3d_physics_world_identity(scene3d_physics(root)), identity);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .42, 1e-5);
    ASSERT_TRUE(scene3d_seek(root, 0));
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[12], 0, 1e-6);
}

TEST_F(Scene3dTest, RootMotionMultipleSourcesPublishOneTargetBatch) {
    auto stage = root_motion_stage(false);
    auto* second = element("rigid-body", root);
    attr(second, "id", "walker2");
    attr(second, "type", "kinematic-position");
    attr(second, "position", "0 0 3");
    attr(second, "root-motion-source", "hips2");
    auto* shape = element("collider", second);
    attr(shape, "id", "capsule2");
    attr(shape, "shape", "capsule");
    attr(shape, "radius", ".25");
    attr(shape, "height", "1");
    auto* source = element("group", second);
    attr(source, "id", "hips2");
    auto* track = layer_track("walk2", "hips2.position", "0 0 0 -2 0 0");
    attr(track, "root-motion", "true");
    attr(track->parent->as_element(), "autoplay", "true");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto* physics = scene3d_physics(root);
    auto generation = scene3d_physics_generation(physics);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    EXPECT_EQ(scene3d_physics_generation(physics), generation + 2);
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .02, 1e-6);
    ASSERT_TRUE(scene3d_physics_pose(physics, second, &pose));
    EXPECT_NEAR(pose.v[12], -.02, 1e-6);
}

TEST_F(Scene3dTest, ExtractedRootTranslationKeepsTheAuthoredPoseInPlace) {
    auto* object = element("group", root);
    attr(object, "id", "root-bone");
    auto* track = layer_track("walk", "root-bone.position", "0 0 0 2 0 0");
    attr(track, "root-motion", "true");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* action = scene3d_animation_action(state, "walk");
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(scene3d_animation_update(state, .5));
    AnimationValue pose = {};
    ASSERT_TRUE(scene3d_animation_value(state, object, "position", &pose));
    EXPECT_DOUBLE_EQ(action->time, .5);
    EXPECT_DOUBLE_EQ(pose.numbers[0], 0);
    ASSERT_TRUE(scene3d_animation_seek(state, .75));
    ASSERT_TRUE(scene3d_animation_value(state, object, "position", &pose));
    EXPECT_DOUBLE_EQ(pose.numbers[0], 0);
}

TEST_F(Scene3dTest, RootTranslationExtractionDoesNotClaimASolverOwnedBodyPose) {
    auto* config = element("physics", root);
    attr(config, "gravity", "0 0 0");
    attr(config, "state", "paused");
    attr(config, "timestep", ".01");
    auto* body = element("rigid-body", root);
    attr(body, "id", "walker");
    attr(body, "type", "dynamic");
    auto* collider = element("collider", body);
    attr(collider, "id", "shape");
    attr(collider, "shape", "sphere");
    attr(collider, "radius", ".25");
    auto* track = layer_track("walk", "walker.position", "0 0 0 2 0 0");
    attr(track, "root-motion", "true");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr) << scene3d_diagnostic(root);
    ASSERT_TRUE(animation_action_play(scene3d_animation_action(state, "walk")));
    ASSERT_TRUE(scene3d_animation_update(state, .5));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), body, &pose));
    EXPECT_FLOAT_EQ(pose.v[12], 0);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), body, &pose));
    EXPECT_FLOAT_EQ(pose.v[12], 0);
}

TEST_F(Scene3dTest, RootMotionRemovingTheLastControllerRetiresItsTickScratchAndCanReattach) {
    auto stage = root_motion_stage(false);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    auto* physics = scene3d_physics(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 10));
    ASSERT_TRUE(stage.body->remove_attribute("root-motion-source"));
    mutated();
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_FALSE(scene3d_physics_has_root_motion(physics));
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .2, 1e-5);
    attr(stage.body, "root-motion-source", "hips");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .22, 1e-5);
}

TEST_F(Scene3dTest, RootRotationBridgeRetainsCopiedTurnsAcrossEditsAndQuietWorldReplay) {
    ASSERT_NE(load_page("test/scene3d/root-motion.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(
        run_js("const world=document.getElementById('world');"
               "document.getElementById('wall').setAttribute('position','5 0 0');"
               "document.getElementById('root-track').setAttribute('values','0 0 0 2 0 0');"
               "const turn=document.createElement('keyframe-track');turn.id='turn';"
               "turn.setAttribute('path','hips.quaternion');turn.setAttribute('times','0 1');"
               "turn.setAttribute('values','0 0 0 1 0 .7071067811865475 0 .7071067811865476');"
               "turn.setAttribute('root-motion','true');document.getElementById('walk').appendChild(turn);"
               "rootRequest('step',50)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(
            run_js("rootResult.root_motion.length===2&&"
                   "rootResult.root_motion.some(m=>m.property==='quaternion'&&m.delta.length===4&&m.total.length===4&&"
                   "Math.abs(m.total[1]-Math.sin(Math.PI/8))<1e-8)&&"
                   "String(rootResult.root_controllers[0].tick)==='50'&&"
                   "Math.abs(rootResult.root_controllers[0].quaternion[1]-Math.sin(Math.PI/8))<1e-8&&"
                   "Math.abs(rootResult.root_controllers[0].achieved_rotation[1]-Math.sin(Math.PI/400))<1e-8&&"
                   "rootEvents.length===1")
                .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(
        run_js("globalThis.savedTurn=rootResult.root_controllers[0];"
               "document.getElementById('turn').setAttribute('values','0 0 0 1 0 1 0 0');rootRequest('step',1)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("Math.abs(rootResult.root_controllers[0].quaternion[1]-Math.sin(46.8*Math.PI/360))<1e-8&&"
                          "Math.abs(savedTurn.quaternion[1]-Math.sin(Math.PI/8))<1e-8&&String(savedTurn.tick)==='50'")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('seek',.5)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("Math.abs(rootResult.root_controllers[0].quaternion[1]-Math.SQRT1_2)<1e-8&&"
                          "String(rootResult.root_controllers[0].tick)==='50'&&"
                          "String(rootResult.root_controllers[0].world_identity)!==String(savedTurn.world_identity)&&"
                          "rootEvents.length===1")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('capabilities')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("rootResult.animation_root_rotation&&rootResult.root_motion_capsule_turns").to_const())
            .asBool());
}

TEST_F(Scene3dTest, TrackMappingBridgePreservesRootMasksTimingAndPixelsAcrossDeclarationPermutations) {
    ASSERT_NE(load_page("test/scene3d/root-motion.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(
        run_js("const turn=document.createElement('keyframe-track');turn.id='mapping-turn';"
               "turn.setAttribute('path','hips.quaternion');turn.setAttribute('times','0 1');"
               "turn.setAttribute('values','0 0 0 1 0 .7071067811865475 0 .7071067811865476');"
               "turn.setAttribute('root-motion','true');document.getElementById('walk').appendChild(turn);"
               "rootRequest('step',9)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.mappingError='';rootRequest('commands',{session:rootResult.session,"
                                      "generation:rootResult.generation,"
                                      "service_generation:rootResult.service_generation,revision:rootResult.revision,"
                                      "world_identity:rootResult.world_identity,sequence:'1',tick:'10',"
                                      "commands:[{op:'mask',clip:'walk',identity:rootResult.clips[0].identity,channel:"
                                      "0,value:.25}]}).catch(e=>{mappingError=String(e)})")));
    pump_js();
    ASSERT_TRUE(
        ItemReader(run_js("mappingError===''&&rootResult&&String(rootResult.pending_commands)==='1'").to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('step',1)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.mappingBefore=rootResult")));
    auto* target = dom_find_element_by_id(page->root, "world");
    ASSERT_NE(target, nullptr);
    auto* image = scene3d_snapshot(target, &ui, 160, 120, 1);
    ASSERT_NE(image, nullptr);
    pixel(image, 80, 60, 255, 0, 0);
    uint64_t signature = hash_fnv1a_64(image->pixels, (size_t)image->pitch * image->height);
    ASSERT_FALSE(
        item_is_error(run_js("document.getElementById('walk').appendChild(document.getElementById('root-track'));"
                             "rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("String(rootResult.clips[0].identity)===String(mappingBefore.clips[0].identity)&&"
                          "Math.abs(rootResult.clips[0].time-.1)<1e-10&&"
                          "Math.abs(rootResult.root_motion.find(m=>m.property==='position').total[0]-.185)<1e-10&&"
                          "String(rootResult.root_motion.find(m=>m.property==='position').epoch)==="
                          "String(mappingBefore.root_motion.find(m=>m.property==='position').epoch)")
                       .to_const())
            .asBool());
    image = scene3d_snapshot(target, &ui, 160, 120, 1);
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(hash_fnv1a_64(image->pixels, (size_t)image->pitch * image->height), signature);
    ASSERT_FALSE(item_is_error(run_js("rootRequest('step',1)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("Math.abs(rootResult.clips[0].time-.11)<1e-10&&"
                          "Math.abs(rootResult.root_motion.find(m=>m.property==='position').total[0]-.190)<1e-10")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(
        run_js("document.getElementById('root-track').setAttribute('weight','.5');rootRequest('step',1)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("Math.abs(rootResult.clips[0].time-.12)<1e-10&&"
                          "Math.abs(rootResult.root_motion.find(m=>m.property==='position').total[0]-.200)<1e-10")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('capabilities')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("rootResult.animation_track_mapping").to_const()).asBool());
}

TEST_F(Scene3dTest, TrackMappingBridgeMatchesDiscreteAndVectorBindingsWhenClipsAndTracksBothReorder) {
    ASSERT_NE(load_page("test/scene3d/root-motion.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(run_js(
        "document.querySelector('animation-marker').setAttribute('min-weight','.49');"
        "const visual=document.querySelector('#hips mesh');visual.id='visual';"
        "const clip=document.createElement('animation-clip');clip.id='extra';clip.setAttribute('autoplay','true');"
        "const scale=document.createElement('keyframe-track');scale.id='mapping-scale';"
        "scale.setAttribute('path','visual.scale');scale.setAttribute('times','0 1');"
        "scale.setAttribute('values','1 1 1 2 2 2');clip.appendChild(scale);"
        "const visible=document.createElement('keyframe-track');visible.id='mapping-visible';"
        "visible.setAttribute('path','visual.visible');visible.setAttribute('times','0 .25 1');"
        "visible.setAttribute('values','false true false');clip.appendChild(visible);"
        "document.getElementById('world').appendChild(clip);rootRequest('step',25)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    ASSERT_FALSE(
        item_is_error(run_js("globalThis.mappingClips=rootResult;"
                             "document.getElementById('extra').appendChild(document.getElementById('mapping-scale'));"
                             "document.getElementById('world').appendChild(document.getElementById('walk'));"
                             "rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("rootResult.clips.every(c=>String(c.identity)===String(mappingClips.clips.find(old=>"
                                  "old.clip===c.clip).identity)"
                                  "&&Math.abs(c.time-.25)<1e-10)&&"
                                  "Math.abs(rootResult.root_motion[0].total[0]-.5)<1e-10&&rootEvents.length===1")
                               .to_const())
                    .asBool());
    auto* target = dom_find_element_by_id(page->root, "world");
    auto* visual = dom_find_element_by_id(page->root, "visual");
    ASSERT_NE(target, nullptr);
    ASSERT_NE(visual, nullptr);
    AnimationValue value = {};
    ASSERT_TRUE(scene3d_animation_value(scene3d_animations(target), visual, "scale", &value));
    EXPECT_NEAR(value.numbers[0], 1.25, 1e-10);
    ASSERT_TRUE(scene3d_animation_value(scene3d_animations(target), visual, "visible", &value));
    EXPECT_EQ(value.type, ANIMATION_BOOLEAN);
    EXPECT_DOUBLE_EQ(value.numbers[0], 1);
    ASSERT_FALSE(item_is_error(run_js("rootRequest('step',100)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("rootResult.clips.every(c=>Math.abs(c.time-.25)<1e-10)&&rootEvents.length===2&&"
                                  "Number(rootEvents[1].sequence)>Number(rootEvents[0].sequence)&&"
                                  "Math.abs(rootResult.root_motion[0].total[0]-2.5)<1e-10")
                               .to_const())
                    .asBool());
}

TEST_F(Scene3dTest, CueReplayBridgeDeliversCopiedAuthoredEventsAndKeepsSeekAndLivePlaybackSeparate) {
    ASSERT_NE(load_page("test/scene3d/root-motion.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('step',10)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    ASSERT_FALSE(
        item_is_error(run_js("globalThis.liveCueSource=rootResult;"
                             "rootRequest('commands',{session:rootResult.session,generation:rootResult.generation,"
                             "service_generation:rootResult.service_generation,revision:rootResult.revision,"
                             "world_identity:rootResult.world_identity,sequence:'1',tick:'20',"
                             "commands:[{op:'weight',clip:'walk',identity:rootResult.clips[0].identity,value:0}]})")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('replay',{from:0,to:.5})")));
    EXPECT_EQ(it2i(run_js("rootEvents.length")), 0);
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("rootResult.authored&&rootResult.delivery_requested&&rootResult.delivery_queued&&String("
                          "rootResult.count)==='1'&&"
                          "String(rootResult.from_tick)==='0'&&String(rootResult.to_tick)==='50'&&"
                          "rootResult.events[0].marker==='footstep'&&Math.abs(rootResult.events[0].time-.25)<1e-10&&"
                          "rootEvents.length===1&&rootEvents[0].replay&&rootEvents[0].replaySequence==='1'&&"
                          "rootEvents[0].sequence==='1'&&rootEvents[0].name==='footstep'&&"
                          "rootEvents[0].actionIdentity===String(liveCueSource.clips[0].identity)")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.savedCueReplay=rootResult;rootRequest('read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("String(rootResult.tick)==='10'&&String(rootResult.pending_commands)==='1'&&"
                                  "String(rootResult.commands_applied)==='0'&&rootResult.paused&&!rootResult.faulted")
                               .to_const())
                    .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(
            run_js(
                "Math.abs(rootResult.clips[0].time-.1)<1e-10&&rootResult.clips[0].weight===1&&"
                "String(rootResult.world_identity)===String(liveCueSource.world_identity)&&"
                "Math.abs(rootResult.root_controllers[0].position[0]-.2)<1e-6&&String(rootResult.event_replays)==='1'")
                .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(
        run_js("document.querySelector('animation-marker').setAttribute('name','changed');rootRequest('seek',.5)")));
    pump_js();
    EXPECT_EQ(it2i(run_js("rootEvents.length")), 1);
    ASSERT_FALSE(item_is_error(run_js("rootRequest('replay',{from:.25,to:1.25,deliver:false})")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("rootEvents.length===1&&!rootResult.delivery_requested&&!rootResult.delivery_queued&&"
                                  "String(rootResult.count)==='2'&&"
                                  "rootResult.events[0].type==='loop'&&rootResult.events[1].marker==='changed'&&"
                                  "Math.abs(rootResult.events[1].time-1.25)<1e-10&&"
                                  "savedCueReplay.events[0].marker==='footstep'&&savedCueReplay.events[0].weight===1&&"
                                  "String(savedCueReplay.generation)!==String(rootResult.generation)")
                               .to_const())
                    .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('capabilities')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("rootResult.animation_event_replay").to_const()).asBool());
}

TEST_F(Scene3dTest, CueReplayDeliveryAdmitsOneOwnedBatchAndRejectsMalformedBuildersBeforeScheduling) {
    ASSERT_NE(load_page("test/scene3d/root-motion.html"), nullptr);
    pump_js();
    ASSERT_FALSE(
        item_is_error(run_js("globalThis.batchProbe=[];document.getElementById('world').addEventListener('batchprobe',"
                             "event=>batchProbe.push(event.marker))")));
    auto* target = dom_find_element_by_id(page->root, "world");
    ASSERT_NE(target, nullptr);
    struct Probe {
        unsigned next;
        bool fail;
    } probe = {};
    auto build = [](void* owner) {
        auto* probe = (Probe*)owner;
        unsigned index = probe->next++;
        if (probe->fail && index == 1)
            return ItemError;
        AnimationTimelineEvent event = {};
        event.type = "batchprobe";
        event.sequence = index + 1;
        snprintf(event.marker, sizeof(event.marker), "record-%u", index);
        return radiant_scene_animation_event_value("probe", 1, event, 1);
    };
    probe.fail = true;
    EXPECT_FALSE(radiant_queue_timing_events(&ui, target, build, &probe, 3));
    EXPECT_EQ(probe.next, 2u);
    pump_js();
    EXPECT_EQ(it2i(run_js("batchProbe.length")), 0);
    probe = {};
    EXPECT_FALSE(radiant_queue_timing_events(&ui, target, build, &probe, ANIMATION_EVENT_LIMIT + 1));
    EXPECT_EQ(probe.next, 0u);
    ASSERT_TRUE(radiant_queue_timing_events(&ui, target, build, &probe, 3));
    EXPECT_EQ(it2i(run_js("batchProbe.length")), 0);
    probe.next = 99;
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("batchProbe.join(',')==='record-0,record-1,record-2'").to_const()).asBool());
}

TEST_F(Scene3dTest, CueReplayQueuedProvenanceDistinguishesOwnerResetsBeforeEitherBatchIsDelivered) {
    ASSERT_NE(load_page("test/scene3d/root-motion.html"), nullptr);
    pump_js();
    ASSERT_FALSE(
        item_is_error(run_js("globalThis.cueDomains=[];document.getElementById('world').addEventListener('marker',"
                             "event=>cueDomains.push({session:event.sceneSession,generation:event.sceneGeneration,"
                             "request:event.replaySequence,sequence:event.sequence,name:event.marker}))")));
    auto* target = dom_find_element_by_id(page->root, "world");
    ASSERT_NE(target, nullptr);
    RootFrame roots(2);
    Rooted<Item> first(roots, agent_command(R"({"operation":"animation_replay_events","from":0,"to":0.5})", target));
    ASSERT_FALSE(item_is_error(first.get()));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"seek","seconds":0})", target)));
    Rooted<Item> second(roots, agent_command(R"({"operation":"animation_replay_events","from":0,"to":0.5})", target));
    ASSERT_FALSE(item_is_error(second.get()));
    EXPECT_EQ(it2u(item_attr(first.get(), "replay_sequence")), 1u);
    EXPECT_EQ(it2u(item_attr(second.get(), "replay_sequence")), 1u);
    EXPECT_NE(it2u(item_attr(first.get(), "generation")), it2u(item_attr(second.get(), "generation")));
    EXPECT_EQ(it2i(run_js("cueDomains.length")), 0);
    char expected[384];
    snprintf(expected, sizeof(expected),
             "globalThis.cueDomainSession='%llu';globalThis.cueDomainGenerations=['%llu','%llu']",
             (unsigned long long)it2u(item_attr(first.get(), "session")),
             (unsigned long long)it2u(item_attr(first.get(), "generation")),
             (unsigned long long)it2u(item_attr(second.get(), "generation")));
    ASSERT_FALSE(item_is_error(run_js(expected)));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("cueDomains.length===2&&cueDomains.every((event,index)=>event.session===cueDomainSession&&"
                          "event.generation===cueDomainGenerations[index]&&event.request==='1'&&event.sequence==='1'&&"
                          "event.name==='footstep')")
                       .to_const())
            .asBool());
}

TEST_F(Scene3dTest, CueReplayDoesNotDeliverAPrefixWhenLaterPrivateRootSamplingFails) {
    ASSERT_NE(load_page("test/scene3d/root-motion.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(
        run_js("const turn=document.createElement('keyframe-track');turn.setAttribute('path','hips.quaternion');"
               "turn.setAttribute('root-motion','true');turn.setAttribute('times','0 .3 .4');"
               "turn.setAttribute('values','0 0 0 1 0 0 0 1 .7071067811865475 0 0 .7071067811865476');"
               "document.getElementById('walk').appendChild(turn);globalThis.cueReplayError='';"
               "rootRequest('replay',{from:0,to:.5}).catch(error=>{cueReplayError=String(error)})")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("cueReplayError.includes('physics')&&rootEvents.length===0").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("String(rootResult.tick)==='0'&&!rootResult.faulted").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("String(rootResult.event_replays)==='0'&&rootResult.clips[0].time===0&&"
                                  "Math.abs(rootResult.root_controllers[0].position[0])<1e-8")
                               .to_const())
                    .asBool());
}

TEST_F(Scene3dTest, AnimationBatchesCrossLambdaJsWithCopiedPlansGenerationsAndApplicationReceipts) {
    ASSERT_NE(load_page("test/scene3d/root-motion.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    ASSERT_FALSE(item_is_error(
        run_js("globalThis.batchSource=rootResult;"
               "globalThis.makeBatch=(s,seq,tick,commands)=>({session:s.session,generation:s.generation,"
               "service_generation:s.service_generation,revision:s.revision,world_identity:s.world_identity,"
               "sequence:String(seq),tick:String(tick),commands});"
               "globalThis.pendingPlan=makeBatch(batchSource,1,batchSource.next_command_tick,["
               "{clip:'walk',identity:batchSource.clips[0].identity,op:'weight',value:.5},"
               "{clip:'walk',identity:batchSource.clips[0].identity,op:'phase',value:.75}]);"
               "rootRequest('commands',pendingPlan)")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(
            run_js("String(rootResult.pending_commands)==='1'&&String(rootResult.commands_applied)==='0'").to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(
        run_js("globalThis.queuedReceipt=rootResult;"
               "pendingPlan.commands[0].value=0;pendingPlan.commands[1].value=.25;rootRequest('step',1)")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("String(rootResult.commands_applied)==='1'&&rootResult.last_command_applied&&"
                          "String(rootResult.last_command_tick)==='1'&&String(rootResult.pending_commands)==='0'")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("rootResult.clips[0].weight===.5&&Math.abs(rootResult.clips[0].time-.76)<1e-10&&"
                                  "String(rootResult.command_revision)==='1'&&Math.abs(rootResult.root_controllers[0]."
                                  "position[0]-.01)<1e-6&&"
                                  "rootEvents.length===0&&String(queuedReceipt.pending_commands)==='1'")
                               .to_const())
                    .asBool());
    ASSERT_FALSE(item_is_error(run_js("pendingPlan.tick='2';globalThis.batchError='';"
                                      "rootRequest('commands',pendingPlan).catch(error=>{batchError=String(error)})")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("batchError.includes('sequence')").to_const()).asBool());
    ASSERT_FALSE(
        item_is_error(run_js("pendingPlan.sequence='2';pendingPlan.tick='10';rootRequest('commands',pendingPlan)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('seek',.02)")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("String(rootResult.commands_rejected)==='1'&&String(rootResult.command_sequence)==='2'&&"
                          "String(rootResult.pending_commands)==='0'&&rootEvents.length===0")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("rootResult.clips[0].weight===1&&Math.abs(rootResult.clips[0].time-.02)<1e-10&&"
                                  "Math.abs(rootResult.root_controllers[0].position[0]-.04)<1e-6&&"
                                  "String(rootResult.world_identity)!==String(batchSource.world_identity)")
                               .to_const())
                    .asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.freshPlan=makeBatch(rootResult,3,rootResult.next_command_tick,["
                                      "{clip:'walk',identity:rootResult.clips[0].identity,op:'weight',value:.25}]);"
                                      "rootRequest('commands',freshPlan)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('step',1)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("rootResult.clips[0].weight===.25&&"
                          "Math.abs(rootResult.root_controllers[0].position[0]-.045)<1e-6&&rootEvents.length===0")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('capabilities')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("rootResult.command_batches&&rootResult.animation_command_batches").to_const()).asBool());
}

TEST_F(Scene3dTest, RootMotionBridgeReportsAchievedMotionAndReplaysQuietlyAcrossEdits) {
    ASSERT_NE(load_page("test/scene3d/root-motion.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('step',80)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("rootResult.root_controllers.length===1&&"
                                  "rootResult.root_controllers[0].body==='walker'&&"
                                  "rootResult.root_controllers[0].source==='hips'&&"
                                  "String(rootResult.root_controllers[0].tick)==='80'&&"
                                  "rootResult.root_controllers[0].blocked&&rootResult.root_controllers[0].wall&&"
                                  "Math.abs(rootResult.root_controllers[0].requested[0]-.02)<1e-10&&"
                                  "Math.abs(rootResult.root_controllers[0].achieved[0])<1e-6&&"
                                  "Math.abs(rootResult.root_controllers[0].achieved[2]-.01)<1e-6&&"
                                  "Math.abs(rootResult.root_controllers[0].position[2]-.8)<1e-5&&"
                                  "Math.abs(rootResult.clips[0].time-.8)<1e-10&&"
                                  "rootEvents.length===1&&rootEvents[0].name==='footstep'")
                               .to_const())
                    .asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.savedRoot=rootResult.root_controllers[0];"
                                      "document.getElementById('wall').setAttribute('position','3 0 0');"
                                      "document.getElementById('root-track').setAttribute('values','0 0 0 4 0 1');"
                                      "rootRequest('step',1)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("!rootResult.root_controllers[0].blocked&&"
                          "Math.abs(rootResult.root_controllers[0].achieved[0]-.04)<1e-6&&"
                          "Math.abs(rootResult.root_controllers[0].position[0]-savedRoot.position[0]-.04)<1e-6&&"
                          "Math.abs(rootResult.clips[0].time-.81)<1e-10&&"
                          "String(savedRoot.tick)==='80'&&savedRoot.blocked")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('seek',.5)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("String(rootResult.root_controllers[0].tick)==='50'&&"
                          "Math.abs(rootResult.root_controllers[0].position[0]-2)<1e-5&&"
                          "Math.abs(rootResult.root_controllers[0].position[2]-.5)<1e-5&&"
                          "Math.abs(rootResult.clips[0].time-.5)<1e-10&&"
                          "String(rootResult.root_controllers[0].world_identity)!==String(savedRoot.world_identity)&&"
                          "rootEvents.length===1&&Math.abs(savedRoot.position[2]-.8)<1e-5")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('step',1)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("rootRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("Math.abs(rootResult.root_controllers[0].position[0]-2.04)<1e-5&&"
                                  "String(rootResult.root_controllers[0].tick)==='51'")
                               .to_const())
                    .asBool());
    ASSERT_FALSE(item_is_error(run_js("rootRequest('capabilities')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("rootResult.root_motion_capsule&&rootResult.root_motion_replay").to_const()).asBool());
}

TEST_F(Scene3dTest, RootTranslationSnapshotsCrossTheLambdaJsBridgeAndSurvivePlanEdits) {
    ASSERT_NE(load_page("test/scene3d/runtime.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(
        run_js("const world=document.getElementById('world');"
               "const node=document.createElement('group');node.id='root-bone';world.appendChild(node);"
               "const clip=document.createElement('animation-clip');clip.id='walk';world.appendChild(clip);"
               "const track=document.createElement('keyframe-track');track.id='root-track';"
               "track.setAttribute('path','root-bone.position');track.setAttribute('times','0 1');"
               "track.setAttribute('values','0 0 0 2 0 "
               "0');track.setAttribute('root-motion','true');clip.appendChild(track);")));
    auto* world = dom_find_element_by_id(page->root->as_element(), "world");
    auto* state = scene3d_prepare_animations(world);
    ASSERT_NE(state, nullptr);
    ASSERT_TRUE(animation_action_play(scene3d_animation_action(state, "walk")));
    ASSERT_TRUE(scene3d_animation_update(state, .5));
    ASSERT_FALSE(item_is_error(run_js("sceneRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("sceneState.root_motion.length===1&&sceneState.root_motion[0].node==='root-bone'&&"
                          "sceneState.root_motion[0].property==='position'&&sceneState.root_motion[0].delta[0]===1&&"
                          "sceneState.root_motion[0].total[0]===1&&sceneState.clips[0].time===.5")
                       .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.previousRoot=sceneState.root_motion[0];"
                                      "document.getElementById('root-track').setAttribute('values','0 0 0 4 0 0');"
                                      "sceneRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(
            run_js("sceneState.root_motion[0].delta[0]===0&&sceneState.root_motion[0].total[0]===1&&"
                   "String(sceneState.root_motion[0].epoch)===String(previousRoot.epoch)&&previousRoot.delta[0]===1&&"
                   "String(sceneState.root_motion[0].sequence)!==String(previousRoot.sequence)")
                .to_const())
            .asBool());
    ASSERT_TRUE(scene3d_animation_update(state, .25));
    ASSERT_FALSE(item_is_error(run_js("sceneRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("sceneState.root_motion[0].total[0]===2&&sceneState.root_motion[0].delta[0]===1&&"
                                  "previousRoot.total[0]===1")
                               .to_const())
                    .asBool());
    ASSERT_TRUE(scene3d_animation_seek(state, .75));
    ASSERT_FALSE(item_is_error(run_js("sceneRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("sceneState.root_motion[0].total[0]===0&&sceneState.root_motion[0].delta[0]===0&&"
                                  "String(sceneState.root_motion[0].epoch)!==String(previousRoot.epoch)")
                               .to_const())
                    .asBool());
    ASSERT_FALSE(item_is_error(run_js("sceneRequest('capabilities')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("sceneState.animation_root_translation===true").to_const()).asBool());
}

TEST_F(Scene3dTest, AnimationMarkerDeclarationsAreAdmittedAndEditsRetainPlayback) {
    auto* object = element("group", root);
    attr(object, "id", "animated");
    auto* track = layer_track("marked", "animated.position", "0 0 0 2 0 0");
    auto* marker = element("animation-marker", track->parent->as_element());
    attr(marker, "name", "footstep");
    attr(marker, "time", ".25");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr) << scene3d_diagnostic(root);
    auto* action = scene3d_animation_action(state, "marked");
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    auto identity = action->identity;
    attr(marker, "time", ".75");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "marked")->time, .5);
    EXPECT_EQ(scene3d_animation_action(state, "marked")->identity, identity);
    attr(marker, "time", "2");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    EXPECT_EQ(scene3d_animations(root), state);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "marked")->time, .5);
}

TEST_F(Scene3dTest, QuietAnimationReconstructionDoesNotSpendTheHostCueBudget) {
    auto* object = element("group", root);
    attr(object, "id", "animated");
    for (const char* name : {"a", "b", "c", "d", "e"}) {
        auto* track = layer_track(name, "animated.position", "0 0 0 2 0 0");
        auto* clip = track->parent->as_element();
        attr(clip, "autoplay", "true");
        for (unsigned i = 0; i < ANIMATION_MARKER_LIMIT; i++) {
            char marker_name[32];
            size_t length = str_uint64_decimal_write(marker_name, i);
            marker_name[length] = 0;
            auto* marker = element("animation-marker", clip);
            attr(marker, "name", marker_name);
            attr(marker, "time", ".005");
            attr(marker, "min-weight", "0");
        }
    }
    struct ReplayOwner {
        Scene3dRuntime* runtime = nullptr;
        Scene3dAnimationState* animation = nullptr;
        ~ReplayOwner() {
            scene3d_animation_destroy(animation);
            scene3d_runtime_destroy(runtime);
        }
    } replay;
    replay.runtime = scene3d_runtime_create(root);
    ASSERT_NE(replay.runtime, nullptr);
    char diagnostic[256] = {};
    replay.animation = scene3d_animation_create(root, diagnostic, sizeof(diagnostic), replay.runtime, true);
    ASSERT_NE(replay.animation, nullptr) << diagnostic;
    // all 320 markers fit the source profile; a silent replay must not enqueue them.
    ASSERT_TRUE(scene3d_runtime_step(replay.runtime, 1));
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(replay.runtime, &stats));
    EXPECT_FALSE(stats.faulted);
    EXPECT_EQ(stats.ticks, 1u);
    EXPECT_NEAR(scene3d_animation_action(replay.animation, "a")->time, stats.timestep, 1e-12);
}

TEST_F(Scene3dTest, AnimationMarkerEventsCopyCrossingProvenanceBeforeQueuedJsDelivery) {
    ASSERT_NE(load_page("test/scene3d/runtime.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(
        run_js("const world=document.getElementById('world');"
               "const object=document.createElement('group');object.id='animated';world.appendChild(object);"
               "const clip=document.createElement('animation-clip');clip.id='marked';world.appendChild(clip);"
               "const track=document.createElement('keyframe-track');"
               "track.setAttribute('path','animated.position');track.setAttribute('times','0 1');"
               "track.setAttribute('values','0 0 0 2 0 0');clip.appendChild(track);"
               "const marker=document.createElement('animation-marker');marker.id='cue';"
               "marker.setAttribute('name','footstep');marker.setAttribute('time','.75');clip.appendChild(marker);"
               "globalThis.animationEvents=[];"
               "for(const type of ['marker','loop','finished'])world.addEventListener(type,event=>"
               "animationEvents.push({type:event.type,clip:event.clip,marker:event.marker,time:event.time,"
               "clipTime:event.clipTime,iteration:event.iteration,direction:event.direction,"
               "weight:event.weight,sequence:event.sequence,revision:event.revision}));")));
    auto* world = dom_find_element_by_id(page->root->as_element(), "world");
    ASSERT_NE(world, nullptr);
    auto* state = scene3d_prepare_animations(world);
    ASSERT_NE(state, nullptr);
    ASSERT_TRUE(animation_action_play(scene3d_animation_action(state, "marked")));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("animationEvents.length===0").to_const()).asBool());
    ASSERT_TRUE(scene3d_animation_update(state, .4));
    // edit and retire the marker's native storage before its queued event is delivered.
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('cue').setAttribute('time','.25')")));
    ASSERT_EQ(scene3d_prepare_animations(world), state);
    pump_js();
    EXPECT_TRUE(
        ItemReader(
            run_js(
                "animationEvents.length===1&&animationEvents[0].type==='marker'&&"
                "animationEvents[0].clip==='marked'&&animationEvents[0].marker==='footstep'&&"
                "animationEvents[0].time===.75&&animationEvents[0].clipTime===.75&&"
                "animationEvents[0].iteration===0&&animationEvents[0].direction===1&&"
                "animationEvents[0].weight===1&&animationEvents[0].sequence==='1'&&animationEvents[0].revision==='1'")
                .to_const())
            .asBool());
    ASSERT_TRUE(scene3d_animation_update(state, .5));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("animationEvents.length===3&&animationEvents[1].type==='loop'&&animationEvents[1].time===1&&"
                          "animationEvents[2].marker==='footstep'&&animationEvents[2].time===1.25&&"
                          "animationEvents[2].iteration===1&&animationEvents[2].sequence==='3'&&"
                          "animationEvents[2].revision==='2'&&animationEvents[0].revision==='1'")
                       .to_const())
            .asBool())
        << ItemReader(run_js("JSON.stringify(animationEvents)").to_const()).cstring();
    ASSERT_TRUE(scene3d_animation_seek(state, 4.5));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("animationEvents.length===3").to_const()).asBool());
}

TEST_F(Scene3dTest, AnimationCompletionEventsUseTheBoundaryTimeAndDoNotRepeatWhileClamped) {
    ASSERT_NE(load_page("test/scene3d/runtime.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(
        run_js("const world=document.getElementById('world');"
               "const object=document.createElement('group');object.id='animated';world.appendChild(object);"
               "const clip=document.createElement('animation-clip');clip.id='once';world.appendChild(clip);"
               "const track=document.createElement('keyframe-track');"
               "track.setAttribute('path','animated.position');track.setAttribute('times','0 1');"
               "track.setAttribute('values','0 0 0 2 0 0');clip.appendChild(track);"
               "globalThis.completions=[];world.addEventListener('finished',event=>completions.push(event));")));
    auto* world = dom_find_element_by_id(page->root->as_element(), "world");
    auto* state = scene3d_prepare_animations(world);
    ASSERT_NE(state, nullptr);
    auto* action = scene3d_animation_action(state, "once");
    action->loop = ANIMATION_LOOP_ONCE;
    action->clamp = true;
    ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    ASSERT_TRUE(scene3d_animation_update(state, 1));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("completions.length===1&&completions[0].time===1&&completions[0].clipTime===1&&"
                                  "completions[0].direction===1&&completions[0].sequence==='1'")
                               .to_const())
                    .asBool());
    ASSERT_TRUE(scene3d_animation_update(state, 1));
    ASSERT_TRUE(scene3d_animation_seek(state, 2));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("completions.length===1").to_const()).asBool());
}

TEST_F(Scene3dTest, AnimationTimingBridgeCopiesTheSelectedPlanThroughLambdaAndJs) {
    ASSERT_NE(load_page("test/scene3d/runtime.html"), nullptr);
    pump_js();
    ASSERT_FALSE(item_is_error(
        run_js("const world=document.getElementById('world');"
               "const marker=document.createElement('group');marker.id='marker';world.appendChild(marker);"
               "const clip=document.createElement('animation-clip');clip.id='observed';world.appendChild(clip);"
               "const track=document.createElement('keyframe-track');track.id='observed-track';"
               "track.setAttribute('path','marker.position');track.setAttribute('times','0 1');"
               "track.setAttribute('values','0 0 0 2 0 0');clip.appendChild(track)")));
    auto* world = dom_find_element_by_id(page->root->as_element(), "world");
    ASSERT_NE(world, nullptr);
    auto* state = scene3d_prepare_animations(world);
    ASSERT_NE(state, nullptr);
    ASSERT_TRUE(animation_action_play(scene3d_animation_action(state, "observed")));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    ASSERT_FALSE(item_is_error(run_js("sceneRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("sceneState.time===.5&&sceneState.clips.length===1&&"
                                  "sceneState.clips[0].clip==='observed'&&sceneState.clips[0].active&&"
                                  "sceneState.clips[0].time===.5")
                               .to_const())
                    .asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.previousTiming=sceneState;"
                                      "document.getElementById('observed-track').setAttribute('values','0 0 0 4 0 0');"
                                      "sceneRequest('animation_read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("sceneState.time===.5&&sceneState.clips[0].time===.5&&"
                                  "String(sceneState.revision)!==String(previousTiming.revision)&&"
                                  "String(sceneState.clips[0].identity)===String(previousTiming.clips[0].identity)&&"
                                  "previousTiming.clips[0].time===.5")
                               .to_const())
                    .asBool());
    EXPECT_EQ(scene3d_animations(world), state);
}

TEST_F(Scene3dTest, MToonRimRespondsToLightingAndRejectsInvalidPower) {
    auto* plane=mesh("plane","#000000","standard");
    auto* material=plane->first_child->next_sibling->as_element();
    attr(material,"mtoon","true");attr(material,"mtoon-rim","#00ff00");
    attr(material,"mtoon-rim-mix","0");attr(material,"mtoon-rim-lift","1");
    attr(material,"mtoon-rim-power","1");pixel(snapshot(),64,64,0,255,0);
    // Without scene lighting, a fully light-mixed rim contributes no color.
    attr(material,"mtoon-rim-mix","1");pixel(snapshot(),64,64,0,0,0);
    attr(material,"mtoon-rim-mix","0");attr(material,"mtoon-rim-lift","0");
    attr(material,"mtoon-rim-power","0");pixel(snapshot(),64,64,0,255,0);
    attr(material,"mtoon-rim-power","-1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"MToon"),nullptr);
    attr(material,"mtoon-rim-power","1");attr(material,"mtoon-rim-lift","1");
    pixel(snapshot(),64,64,0,255,0);
}

TEST_F(Scene3dTest, MToonMatcapUsesGeneratedCoordinatesWithoutMeshUvs) {
    auto* plane=buffer_quad("standard");auto* material=plane->last_child->as_element();
    auto* image=map_texture("matcap","test/scene3d/assets/vrm/mtoon-shade.png");
    attr(image,"uv-set","1");attr(material,"color","#000000");attr(material,"mtoon","true");
    attr(material,"mtoon-rim-mix","0");attr(material,"mtoon-matcap-texture","matcap");
    pixel(snapshot(),64,64,128,128,128);
    attr(material,"mtoon-matcap","#ff0000");pixel(snapshot(),64,64,128,0,0);
    // Sharing this texture with a UV-based rim must still validate that UV stream.
    attr(material,"mtoon-rim-texture","matcap");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"absent texture coordinate"),nullptr);
}

TEST_F(Scene3dTest, MToonGiEqualizationBlendsDirectionalIndirectLight) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");attr(root,"background","#000000");
    auto* sky=element("light",root);attr(sky,"type","hemisphere");attr(sky,"ground-color","#000000");
    DomElement* materials[2];
    for (unsigned i=0;i<2;i++) {
        auto* object=buffer_quad("standard");auto* geometry=object->first_child->as_element();
        attr(object,"position",i?"1 0 0":"-1 0 0");attr(object,"scale",".4 .4 .4");
        attr(geometry,"normals",i?"0 -1 0 0 -1 0 0 -1 0 0 -1 0":"0 1 0 0 1 0 0 1 0 0 1 0");
        materials[i]=object->last_child->as_element();attr(materials[i],"mtoon","true");
        attr(materials[i],"mtoon-gi-equalization","0");
    }
    auto* image=snapshot();ASSERT_NE(image,nullptr);
    const uint8_t* up=(const uint8_t*)image->pixels+64*image->pitch+32*4;
    const uint8_t* down=(const uint8_t*)image->pixels+64*image->pitch+96*4;
    unsigned directional_up=up[0],directional_down=down[0];
    EXPECT_GT(directional_up,100u);EXPECT_LT(directional_down,5u);
    for (auto* material:materials) attr(material,"mtoon-gi-equalization",".5");
    image=snapshot();ASSERT_NE(image,nullptr);
    up=(const uint8_t*)image->pixels+64*image->pitch+32*4;
    down=(const uint8_t*)image->pixels+64*image->pitch+96*4;
    EXPECT_NEAR(up[0],srgb_byte(.75f/(float)M_PI),2);
    EXPECT_NEAR(down[0],srgb_byte(.25f/(float)M_PI),2);
    for (auto* material:materials) attr(material,"mtoon-gi-equalization","1");
    image=snapshot();ASSERT_NE(image,nullptr);
    up=(const uint8_t*)image->pixels+64*image->pitch+32*4;
    down=(const uint8_t*)image->pixels+64*image->pitch+96*4;
    EXPECT_NEAR(up[0],down[0],1);EXPECT_GT(up[0],directional_down);EXPECT_LT(up[0],directional_up);
    attr(materials[0],"mtoon-gi-equalization","1.1");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"MToon"),nullptr);
}

TEST_F(Scene3dTest, MToonGiEqualizationAveragesImageBasedLighting) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");attr(root,"background","#000000");
    auto* environment=element("environment",root);attr(environment,"id","gi-room");attr(root,"environment","gi-room");
    for (unsigned i=0;i<2;i++) {
        auto* wall=mesh("plane",i?"#0000ff":"#ff0000","basic",environment);
        attr(wall,"position",i?"0 -1 0":"0 1 0");attr(wall,"rotation","1.57079632679 0 0");
        attr(wall,"scale","8 8 1");attr(wall->last_child->as_element(),"side","double");
    }
    DomElement* materials[2];
    for (unsigned i=0;i<2;i++) {
        auto* object=buffer_quad("standard");auto* geometry=object->first_child->as_element();
        attr(object,"position",i?"1 0 0":"-1 0 0");attr(object,"scale",".4 .4 .4");
        attr(geometry,"normals",i?"0 -1 0 0 -1 0 0 -1 0 0 -1 0":"0 1 0 0 1 0 0 1 0 0 1 0");
        materials[i]=object->last_child->as_element();attr(materials[i],"mtoon","true");
        attr(materials[i],"mtoon-gi-equalization","0");
    }
    auto* image=snapshot();ASSERT_NE(image,nullptr);
    const uint8_t* up=(const uint8_t*)image->pixels+64*image->pitch+32*4;
    const uint8_t* down=(const uint8_t*)image->pixels+64*image->pitch+96*4;
    EXPECT_GT(up[0],up[2]);EXPECT_GT(down[2],down[0]);
    for (auto* material:materials) attr(material,"mtoon-gi-equalization","1");
    image=snapshot();ASSERT_NE(image,nullptr);
    up=(const uint8_t*)image->pixels+64*image->pitch+32*4;
    down=(const uint8_t*)image->pixels+64*image->pitch+96*4;
    EXPECT_NEAR(up[0],down[0],1);EXPECT_NEAR(up[2],down[2],1);
    EXPECT_GT(up[0],0);EXPECT_GT(up[2],0);
}

TEST_F(Scene3dTest, MToonOutlineExpandsBackFacesAndValidatesMode) {
    attr(root,"background","#000000");
    auto* object=mesh("box","#000000","standard");auto* material=object->last_child->as_element();
    attr(material,"mtoon","true");attr(material,"mtoon-outline","#ff0000");
    attr(material,"mtoon-outline-width","0.15");attr(material,"mtoon-outline-mix","0");
    auto count_red = [](const auto* image) {
        unsigned count=0;
        for (unsigned y=0;y<128;y++) for (unsigned x=0;x<128;x++) {
            const uint8_t* p=(const uint8_t*)image->pixels+y*image->pitch+x*4;
            if (p[0]>180 && p[1]<10 && p[2]<10) count++;
        }
        return count;
    };
    auto* image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(count_red(image),0u);
    attr(material,"mtoon-outline-mode","world");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_GT(count_red(image),100u);
    attr(material,"mtoon-outline-mode","screen");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_GT(count_red(image),100u);
    attr(material,"mtoon-outline-mode","invalid");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"MToon outline"),nullptr);
}

TEST_F(Scene3dTest, MToonOutlineFollowsMorphAndSkinDeformation) {
    attr(root,"background","#000000");attr(camera,"type","orthographic");attr(camera,"view_height","4");
    auto* object=buffer_quad("standard");auto* geometry=object->first_child->as_element();
    auto* material=object->last_child->as_element();
    attr(geometry,"positions","-.5 -.5 0 .5 -.5 0 .5 .5 0 -.5 .5 0");
    attr(geometry,"indices","0 1 2 0 2 3 2 1 0 3 2 0");
    attr(geometry,"normals","1 0 0 1 0 0 1 0 0 1 0 0");
    attr(geometry,"morph-positions",".5 0 0 .5 0 0 .5 0 0 .5 0 0");
    attr(geometry,"skin-indices","0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0");
    attr(geometry,"skin-weights","1 0 0 0 1 0 0 0 1 0 0 0 1 0 0 0");
    auto* rig=element("skeleton",root);attr(rig,"id","outline-rig");
    auto* bone=element("bone",rig);attr(bone,"id","outline-bone");
    // An authored inverse bind keeps a bone edit from redefining the rest pose.
    attr(bone,"inverse-bind-matrix","1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1");attr(object,"skeleton","outline-rig");
    attr(object,"morph-weights","0");attr(material,"color","#000000");attr(material,"mtoon","true");
    attr(material,"mtoon-outline-mode","world");attr(material,"mtoon-outline-width",".3");
    attr(material,"mtoon-outline","#ff0000");attr(material,"mtoon-outline-mix","0");
    auto center = [](const ImageSurface* image) {
        unsigned count=0,sum=0;
        for (unsigned y=0;y<128;y++) for (unsigned x=0;x<128;x++) {
            const uint8_t* p=(const uint8_t*)image->pixels+y*image->pitch+x*4;
            if (p[0]>180 && p[1]<10 && p[2]<10) {count++;sum+=x;}
        }
        return count ? (float)sum/count : -1.f;
    };
    auto* image=snapshot();ASSERT_NE(image,nullptr);float initial=center(image);ASSERT_GT(initial,0);
    attr(object,"morph-weights","1");image=snapshot();ASSERT_NE(image,nullptr);float morphed=center(image);
    EXPECT_GT(morphed,initial+10);
    attr(bone,"position",".5 0 0");image=snapshot();ASSERT_NE(image,nullptr);
    EXPECT_GT(center(image),morphed+10);
}

TEST_F(Scene3dTest, MToonOutlineKeepsVisibleEdgeOutsideMeshFrustum) {
    attr(root,"background","#000000");attr(camera,"type","orthographic");attr(camera,"view_height","4");
    auto* object=buffer_quad("standard");auto* geometry=object->first_child->as_element();
    auto* material=object->last_child->as_element();
    attr(geometry,"positions","-.5 -.5 0 .5 -.5 0 .5 .5 0 -.5 .5 0");
    attr(geometry,"indices","0 1 2 0 2 3 2 1 0 3 2 0");
    attr(geometry,"normals","-1 0 0 -1 0 0 -1 0 0 -1 0 0");attr(object,"position","2.6 0 0");
    attr(material,"color","#000000");attr(material,"mtoon","true");attr(material,"mtoon-outline","#ff0000");
    attr(material,"mtoon-outline-mix","0");
    auto red_count=[](const ImageSurface* image) {
        unsigned count=0;
        for (unsigned y=0;y<128;y++) for (unsigned x=0;x<128;x++) {
            const uint8_t* p=(const uint8_t*)image->pixels+y*image->pitch+x*4;
            if (p[0]>180 && p[1]<10 && p[2]<10) count++;
        }
        return count;
    };
    for (unsigned instance=0;instance<2;instance++) for (const char* mode : {"world","screen"}) {
        if (instance) {
            attr(object,"position","3.1 0 0");
            attr(object,"instances","2 0 0 0 0 .5 0 0 0 0 1 0 0 0 0 1");
        }
        attr(material,"mtoon-outline-mode",mode);attr(material,"mtoon-outline-width",!strcmp(mode,"world")?".3":".1");
        attr(object,"frustum-culling","false");auto* image=snapshot();ASSERT_NE(image,nullptr);
        unsigned reference=red_count(image);ASSERT_GT(reference,0u);
        attr(object,"frustum-culling","true");image=snapshot();ASSERT_NE(image,nullptr);
        EXPECT_EQ(red_count(image),reference);
    }
}

TEST_F(Scene3dTest, MToonUvAnimationUsesSceneClockAndPreservesAudioClockWork) {
    auto* object=buffer_quad("standard");auto* geometry=object->first_child->as_element();
    auto* material=object->last_child->as_element();
    attr(geometry,"uvs",".1 .1 .1 .1 .1 .1 .1 .1");
    auto* texture=map_texture("moving-rim","test/scene3d/assets/fidelity/colors.png");
    attr(texture,"wrap-s","10497");attr(texture,"wrap-t","10497");
    attr(material,"color","#000000");attr(material,"mtoon","true");attr(material,"mtoon-rim","#ffffff");
    attr(material,"mtoon-rim-mix","0");attr(material,"mtoon-rim-power","0");
    attr(material,"mtoon-rim-texture","moving-rim");attr(material,"mtoon-uv-scroll-x","1");
    auto* image=snapshot();ASSERT_NE(image,nullptr);
    const uint8_t* p=(const uint8_t*)image->pixels+64*image->pitch+64*4;
    uint8_t original[3]={p[0],p[1],p[2]};
    auto* runtime=scene3d_runtime(root);ASSERT_NE(runtime,nullptr);
    ASSERT_TRUE(scene3d_runtime_step(runtime,60));EXPECT_NEAR(scene3d_runtime_sampled_time(runtime),.5,1e-6);
    image=snapshot();ASSERT_NE(image,nullptr);
    p=(const uint8_t*)image->pixels+64*image->pitch+64*4;
    EXPECT_TRUE(p[0]!=original[0] || p[1]!=original[1] || p[2]!=original[2])
        << "before " << (unsigned)original[0] << "," << (unsigned)original[1] << "," << (unsigned)original[2]
        << " after " << (unsigned)p[0] << "," << (unsigned)p[1] << "," << (unsigned)p[2];
    ASSERT_TRUE(scene3d_runtime_reset_clock(runtime,0));image=snapshot();ASSERT_NE(image,nullptr);
    p=(const uint8_t*)image->pixels+64*image->pitch+64*4;
    EXPECT_EQ(p[0],original[0]);EXPECT_EQ(p[1],original[1]);EXPECT_EQ(p[2],original[2]);
    // Disabling material animation must not clear another observer's clock request.
    ASSERT_TRUE(scene3d_runtime_clock_work(runtime,true));attr(material,"mtoon-uv-scroll-x","0");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_runtime_pause(runtime,false));ASSERT_TRUE(scene3d_runtime_advance(runtime,.1));
    Scene3dRuntimeStats stats={};ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_GT(stats.time,0);
}

TEST_F(Scene3dTest, MToonUvAnimationUpdatesMaskedShadowCoverage) {
    mesh("plane","#ff0000","lambert");
    auto* light=element("light",root);attr(light,"type","directional");attr(light,"position","3 0 3");
    attr(light,"cast-shadow","true");attr(light,"shadow-map-size","512");
    auto* caster=buffer_quad("standard");auto* geometry=caster->first_child->as_element();
    auto* material=caster->last_child->as_element();
    attr(caster,"position",".75 0 .75");attr(caster,"scale",".4 .4 .4");attr(caster,"cast-shadow","true");
    attr(geometry,"uvs",".1 .1 .1 .1 .1 .1 .1 .1");
    auto* texture=map_texture("uv-shadow","test/scene3d/assets/fidelity/layers.png");
    map_texture("uv-shadow-mask","test/scene3d/assets/vrm/mtoon-shade.png");
    attr(texture,"wrap-s","10497");attr(material,"texture","uv-shadow");attr(material,"mtoon","true");
    attr(material,"alpha-mode","mask");attr(material,"alpha-cutoff",".75");attr(material,"side","double");
    attr(material,"mtoon-uv-mask-texture","uv-shadow-mask");attr(material,"mtoon-uv-scroll-x","2");
    auto* image=snapshot();ASSERT_NE(image,nullptr);
    const uint8_t* p=(const uint8_t*)image->pixels+64*image->pitch+64*4;unsigned initial=p[0];
    Scene3dStats before={},after={};ASSERT_TRUE(scene3d_stats(root,&before));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),60));image=snapshot();ASSERT_NE(image,nullptr);
    p=(const uint8_t*)image->pixels+64*image->pitch+64*4;
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_GT(after.shadow_passes,before.shadow_passes);
    EXPECT_NE(p[0],initial);
}

TEST_F(Scene3dTest, MToonUvAnimationUsesMaskCoordinateSetBeforeTextureTransform) {
    auto* object=buffer_quad("standard");auto* geometry=object->first_child->as_element();
    auto* material=object->last_child->as_element();
    attr(geometry,"uvs",".1 .6 .1 .6 .1 .6 .1 .6");
    attr(geometry,"uvs1",".1 .1 .1 .1 .1 .1 .1 .1");
    auto* color=map_texture("uv-color","test/scene3d/assets/fidelity/colors.png");
    attr(color,"uv-set","1");attr(color,"uv-transform",".5 0 .25 0 1 0");
    auto* mask=map_texture("uv-mask","test/scene3d/assets/fidelity/colors.png");attr(mask,"uv-set","0");
    attr(material,"color","#000000");attr(material,"mtoon","true");attr(material,"mtoon-rim","#ffffff");
    attr(material,"mtoon-rim-mix","0");attr(material,"mtoon-rim-power","0");
    attr(material,"mtoon-rim-texture","uv-color");attr(material,"mtoon-uv-mask-texture","uv-mask");
    attr(material,"mtoon-uv-scroll-x","1");
    auto* image=snapshot();ASSERT_NE(image,nullptr);
    const uint8_t* p=(const uint8_t*)image->pixels+64*image->pitch+64*4;
    uint8_t original[3]={p[0],p[1],p[2]};
    auto* runtime=scene3d_runtime(root);ASSERT_TRUE(scene3d_runtime_step(runtime,60));
    image=snapshot();ASSERT_NE(image,nullptr);p=(const uint8_t*)image->pixels+64*image->pitch+64*4;
    EXPECT_EQ(p[0],original[0]);EXPECT_EQ(p[1],original[1]);EXPECT_EQ(p[2],original[2]);
    // The second UV set samples the mask's blue texel; the transformed color then crosses a texel boundary.
    attr(mask,"uv-set","1");image=snapshot();ASSERT_NE(image,nullptr);
    p=(const uint8_t*)image->pixels+64*image->pitch+64*4;
    EXPECT_TRUE(p[0]!=original[0] || p[1]!=original[1] || p[2]!=original[2]);
}

TEST_F(Scene3dTest, MToonTransparentDepthWritesAndQueueOffsetsControlOverlap) {
    attr(root,"background","#000000");
    auto* front=mesh("plane","#000000","standard");auto* rear=mesh("plane","#000000","standard");
    attr(front,"position","0 0 0.5");
    auto* near_material=front->last_child->as_element();auto* far_material=rear->last_child->as_element();
    for(auto* material:{near_material,far_material}) {
        attr(material,"mtoon","true");attr(material,"alpha-mode","blend");attr(material,"opacity","0.5");
        attr(material,"mtoon-rim-mix","0");attr(material,"mtoon-rim-power","0");
    }
    attr(near_material,"mtoon-rim","#00ff00");attr(far_material,"mtoon-rim","#ff0000");
    attr(near_material,"mtoon-zwrite","true");
    auto* image=snapshot();ASSERT_NE(image,nullptr);
    const uint8_t* p=(const uint8_t*)image->pixels+64*image->pitch+64*4;
    EXPECT_LT(p[0],4);EXPECT_GT(p[1],100);
    // Without depth writes, the farther red surface contributes before the nearer green one.
    attr(near_material,"mtoon-zwrite","false");image=snapshot();ASSERT_NE(image,nullptr);
    p=(const uint8_t*)image->pixels+64*image->pitch+64*4;EXPECT_GT(p[0],50);EXPECT_GT(p[1],p[0]);
    // A lower blend queue intentionally draws green before red, despite their depth order.
    attr(near_material,"mtoon-queue","-1");image=snapshot();ASSERT_NE(image,nullptr);
    p=(const uint8_t*)image->pixels+64*image->pitch+64*4;EXPECT_GT(p[0],p[1]);
    attr(near_material,"mtoon-queue","1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"MToon"),nullptr);
}

TEST_F(Scene3dTest, MToonOpaqueQueuePrecedesMaskedAtEqualDepth) {
    auto* masked=mesh("plane","#000000","standard");auto* opaque=mesh("plane","#000000","standard");
    auto* mask_material=masked->last_child->as_element();auto* opaque_material=opaque->last_child->as_element();
    for(auto* material:{mask_material,opaque_material}) {
        attr(material,"mtoon","true");attr(material,"mtoon-rim-mix","0");
        attr(material,"mtoon-rim-power","0");
    }
    attr(mask_material,"alpha-mode","mask");attr(mask_material,"mtoon-rim","#00ff00");
    attr(opaque_material,"alpha-mode","opaque");attr(opaque_material,"mtoon-rim","#ff0000");
    pixel(snapshot(),64,64,255,0,0);
}

TEST_F(Scene3dTest, CameraAndMaterialEditsRetainDrawsButStructuralEditsReproject) {
    DomElement* plane=mesh();pixel(snapshot(),64,64,255,0,0);
    Scene3dStats before={},after={};ASSERT_TRUE(scene3d_stats(root,&before));
    attr(camera,"position","0 0 3");attr(camera,"fov","60");
    pixel(snapshot(),30,64,255,0,0);
    ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(after.projection_generation,before.projection_generation);
    EXPECT_GT(after.snapshot_generation,before.snapshot_generation);
    EXPECT_EQ(after.graphics.resources,before.graphics.resources);
    EXPECT_EQ(after.graphics.allocated_bytes,before.graphics.allocated_bytes);
    // a camera error clears the old image, and repair keeps the valid retained geometry.
    attr(camera,"near","-1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"camera"),nullptr);
    attr(camera,"near","0.1");pixel(snapshot(),64,64,255,0,0);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(after.projection_generation,before.projection_generation);
    attr(camera,"position","0 0 4");attr(plane->first_child->next_sibling->as_element(),"color","#00ff00");
    auto* mixed=snapshot();pixel(mixed,64,64,0,255,0);pixel(mixed,30,64,0,0,0,0);
    // A value-only material edit and camera move both publish on retained draws.
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(after.projection_generation,before.projection_generation);
    EXPECT_GT(after.snapshot_generation,before.snapshot_generation);
    EXPECT_EQ(after.graphics.resources,before.graphics.resources);
    EXPECT_EQ(after.graphics.allocated_bytes,before.graphics.allocated_bytes);
    EXPECT_EQ(after.projection_patches, before.projection_patches);
    // an opaque edit needs only the material sample. Malformed text must
    // still fail validation even when the previous projection was usable.
    DomElement* paint = plane->first_child->next_sibling->as_element();
    attr(paint, "color", "#badhex");
    EXPECT_EQ(scene3d_snapshot(root, &ui, 128, 128, 1), nullptr);
    attr(paint, "color", "#00ff00");
    pixel(snapshot(), 64, 64, 0, 255, 0);
    // camera IDs and children are structural: they must still pass the full validator.
    attr(camera,"id","missing");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    attr(camera,"id","main");pixel(snapshot(),64,64,0,255,0);
    DomElement* child=element("group",camera);mutated();
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    camera->remove_child(child);mutated();pixel(snapshot(),64,64,0,255,0);
    ASSERT_TRUE(scene3d_stats(root,&before));
    // parent transforms move scene objects too, even when a camera changes in the same turn.
    attr(root,"position","0.5 0 0");attr(camera,"fov","75");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(after.projection_generation,before.projection_generation+1);
}

TEST_F(Scene3dTest, TypedScalarEditsInvalidateWithoutReplacingTheBackingElement) {
    ASSERT_NE(load_page("test/scene3d/mixed.html"),nullptr);
    DomElement* scene=dom_find_element_by_id(page->root->as_element(),"viewport");ASSERT_NE(scene,nullptr);
    ASSERT_TRUE(scene->set_attribute("tone-mapping","neutral"));
    MarkEditor editor(page,EDIT_MODE_INLINE);Item backing={.element=dom_element_backing(scene)};
    ASSERT_EQ(editor.elmt_update_attr(backing,"exposure",editor.builder()->createFloat(.25)).element,backing.element);
    mutated(scene);
    pixel(scene3d_snapshot(scene,&ui,128,128,1),64,64,137,0,0);
    Scene3dStats before={},after={};ASSERT_TRUE(scene3d_stats(scene,&before));
    ASSERT_EQ(editor.elmt_update_attr(backing,"exposure",editor.builder()->createFloat(.5)).element,backing.element);
    mutated(scene);
    pixel(scene3d_snapshot(scene,&ui,128,128,1),64,64,188,0,0);
    ASSERT_TRUE(scene3d_stats(scene,&after));EXPECT_EQ(after.projection_generation,before.projection_generation+1);
}

TEST_F(Scene3dTest, EnvironmentAndHemisphereLightAndCaptureOnlyWhenTheEnvironmentChanges) {
    // a hemisphere light seen side-on lights a Lambert plane halfway between ground and sky
    DomElement* plane=mesh("plane","#ff0000","lambert");
    DomElement* hemisphere=element("light",root);attr(hemisphere,"type","hemisphere");attr(hemisphere,"ground-color","#000000");
    pixel(snapshot(),64,64,188,0,0);
    DomElement* second=element("light",root);attr(second,"type","hemisphere");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"hemisphere light quota"),nullptr);
    root->remove_child(second);root->remove_child(hemisphere);mutated();
    pixel(snapshot(),64,64,0,0,0);
    // a uniformly glowing box around the capture point: every prefiltered level holds its radiance,
    // which lights the Lambert plane as an ambient light of that color would; the box itself is never drawn
    DomElement* environment=element("environment",root);attr(environment,"id","glow");
    DomElement* walls=mesh("box","#000000","basic",environment);DomElement* glow=walls->first_child->next_sibling->as_element();
    attr(glow,"side","back");attr(glow,"emissive","#ffffff");attr(glow,"emissive-intensity","0.5");
    pixel(snapshot(),64,64,0,0,0);
    Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.environment_builds,0u);
    attr(root,"environment","glow");
    ImageSurface* image=snapshot();pixel(image,64,64,188,0,0);pixel(image,2,2,0,0,0,0);
    ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.environment_builds,1u);
    attr(root,"environment-intensity","0.25");pixel(snapshot(),64,64,99,0,0);
    // camera and view changes re-project without capturing again; the environment's own content does capture
    attr(camera,"fov","60");attr(plane,"position","0 0 -0.5");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.environment_builds,1u);
    attr(glow,"emissive-intensity","1");attr(root,"environment-intensity","1");pixel(snapshot(),64,64,255,0,0);
    ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.environment_builds,2u);
    scene3d_context_lost(root);pixel(snapshot(),64,64,255,0,0);
    ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.environment_builds,3u);
    // an environment is a scene of its own: no cameras, no nesting, and the scene must name one that exists
    attr(root,"environment","missing");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"names no environment"),nullptr);
    attr(root,"environment","glow");DomElement* inner=element("camera",environment);attr(inner,"type","perspective");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"cameras"),nullptr);
    environment->remove_child(inner);element("environment",environment);mutated();
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"cannot nest"),nullptr);
}

TEST_F(Scene3dTest, PbrTracksChangePixelsAndRestoreAuthoredValuesWithoutReprojection) {
    attr(camera,"type","orthographic");attr(camera,"view_height","3");
    DomElement* plane=mesh("plane","#b97836","standard");attr(plane,"id","surface");
    DomElement* material=plane->last_child->as_element();attr(material,"roughness","0.35");
    DomElement* caster=mesh("box","#ffffff","lambert");attr(caster,"position","0.4 0 1");attr(caster,"scale","0.2 0.3 0.2");
    DomElement* sun=element("light",root);attr(sun,"id","sun");attr(sun,"type","directional");
    attr(sun,"position","2 1 4");attr(sun,"cast-shadow","true");attr(sun,"shadow-map-size","512");
    DomElement* clip=element("animation-clip",root);attr(clip,"id","finish");
    DomElement* track=element("keyframe-track",clip);attr(track,"times","0 1");
    struct Case { const char* path;const char* type;const char* values;const char* property;double sample; };
    const Case cases[]={
        {"surface.material.metalness","number","0 1","metalness",.75},
        {"surface.material.roughness","number","0.1 0.9","roughness",.7},
        {"surface.material.emissive","color","0 0 0 0 1 0","emissive",.75},
        {"sun.shadow-softness","number","0 8","shadow-softness",6}
    };
    for(const auto& item:cases) {
        SCOPED_TRACE(item.path);attr(track,"path",item.path);attr(track,"type",item.type);attr(track,"values",item.values);
        ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);
        uint64_t authored=hash_fnv1a_64(image->pixels,(size_t)image->pitch*image->height);
        Scene3dAnimationState* state=scene3d_animations(root);ASSERT_NE(state,nullptr);
        AnimationActionState* action=scene3d_animation_action(state,"finish");ASSERT_NE(action,nullptr);
        ASSERT_TRUE(animation_action_play(action));ASSERT_TRUE(scene3d_animation_seek(state,.75));
        bool softness=!strcmp(item.property,"shadow-softness");
        AnimationValue value={};ASSERT_TRUE(scene3d_animation_value(state,softness?sun:material,item.property,&value));
        EXPECT_NEAR(value.numbers[!strcmp(item.type,"color")?1:0],item.sample,1e-6);
        Scene3dStats before={};ASSERT_TRUE(scene3d_stats(root,&before));
        image=snapshot();ASSERT_NE(image,nullptr);
        EXPECT_NE(hash_fnv1a_64(image->pixels,(size_t)image->pitch*image->height),authored);
        Scene3dStats after={};ASSERT_TRUE(scene3d_stats(root,&after));
        EXPECT_EQ(after.projection_generation,before.projection_generation);
        EXPECT_EQ(after.environment_builds,before.environment_builds);
        EXPECT_EQ(after.graphics.gpu_bytes,before.graphics.gpu_bytes);
        // softness changes receiving PCF, so the cached caster depth stays valid.
        if(softness) EXPECT_EQ(after.shadow_passes,before.shadow_passes);
        ASSERT_TRUE(animation_action_stop(action));ASSERT_TRUE(scene3d_animation_update(state,0));
        image=snapshot();ASSERT_NE(image,nullptr);
        EXPECT_EQ(hash_fnv1a_64(image->pixels,(size_t)image->pitch*image->height),authored);
    }
}

TEST_F(Scene3dTest, PbrTrackRangesRejectInvalidSamplesAndRecoverAfterSeek) {
    DomElement* object=mesh("plane","#ffffff","standard");attr(object,"id","surface");
    DomElement* sun=element("light",root);attr(sun,"id","sun");attr(sun,"type","directional");attr(sun,"position","0 0 4");
    DomElement* clip=element("animation-clip",root);attr(clip,"id","finish");
    DomElement* track=element("keyframe-track",clip);attr(track,"type","number");attr(track,"times","0 1");
    const char* paths[]={"surface.material.metalness","surface.material.roughness","sun.shadow-softness"};
    for(const char* path:paths) {
        SCOPED_TRACE(path);attr(track,"path",path);attr(track,"values",!strcmp(path,"sun.shadow-softness")?"0 32":"0 2");
        ASSERT_NE(snapshot(),nullptr);Scene3dAnimationState* state=scene3d_animations(root);ASSERT_NE(state,nullptr);
        ASSERT_TRUE(animation_action_play(scene3d_animation_action(state,"finish")));ASSERT_TRUE(scene3d_animation_seek(state,.75));
        EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
        EXPECT_NE(strstr(scene3d_diagnostic(root),"invalid"),nullptr);
        ASSERT_TRUE(scene3d_animation_seek(state,0));ASSERT_NE(snapshot(),nullptr);
    }
    attr(object->last_child->as_element(),"type","lambert");attr(track,"path",paths[0]);
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"binding"),nullptr);
}

TEST_F(Scene3dTest, ShadowMapsDarkenReceiversAndRenderOnlyWhenTheirCastersOrFrameChange) {
    // a light at 45 degrees; a small box on its axis shadows the middle of a Lambert plane facing the camera
    DomElement* plane=mesh("plane","#ff0000","lambert");
    DomElement* sun=element("light",root);attr(sun,"type","directional");attr(sun,"position","3 0 3");attr(sun,"cast-shadow","true");
    DomElement* caster=mesh("box","#00ff00","lambert");attr(caster->first_child->as_element(),"size","0.3 0.3 0.3");attr(caster,"position","0.75 0 0.75");
    ImageSurface* image=snapshot();
    // in shadow nothing lights the plane; beside it the light falls at 45 degrees (cos 45 = 0.707 linear)
    pixel(image,64,64,0,0,0);pixel(image,52,64,218,0,0);
    Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.shadow_passes,1u);
    // camera moves never redraw the map; moving a caster does
    attr(camera,"fov","80");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.shadow_passes,1u);
    attr(caster,"position","0.75 0.4 0.75");pixel(snapshot(),64,64,218,0,0);
    ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.shadow_passes,2u);
    // a mesh that opts out casts no shadow; a receiver that opts out is lit
    attr(caster,"position","0.75 0 0.75");attr(caster,"cast-shadow","false");pixel(snapshot(),64,64,218,0,0);
    attr(caster,"cast-shadow","true");attr(plane,"receive-shadow","false");pixel(snapshot(),64,64,218,0,0);
    attr(plane,"receive-shadow","true");attr(sun,"shadow-intensity","0.5");pixel(snapshot(),64,64,160,0,0);
    // ambient and hemisphere lights cast nothing; at most four lights cast
    DomElement* ambient=element("light",root);attr(ambient,"type","ambient");attr(ambient,"cast-shadow","true");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"directional, point or spot"),nullptr);
    root->remove_child(ambient);mutated();
    for (unsigned i=0;i<4;i++) {
        DomElement* extra=element("light",root);attr(extra,"type","directional");attr(extra,"position","0 1 1");attr(extra,"cast-shadow","true");
    }
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"shadow light quota"),nullptr);
}

TEST_F(Scene3dTest, PointLightCubeShadowsDarkenReceiversInEveryDirection) {
    // a point light between the camera and a Lambert plane; a small box on the line to the plane's centre shadows it
    DomElement* plane=mesh("plane","#ff0000","lambert");(void)plane;
    DomElement* lamp=element("light",root);attr(lamp,"type","point");attr(lamp,"position","1 0 2");attr(lamp,"cast-shadow","true");
    DomElement* caster=mesh("box","#00ff00","lambert");attr(caster->first_child->as_element(),"size","0.2 0.2 0.2");attr(caster,"position","0.5 0 1");
    ImageSurface* image=snapshot();
    // beside the shadow the lamp lights the plane by inverse-square falloff (0.107 linear at x = -0.75)
    pixel(image,64,64,0,0,0);pixel(image,52,64,92,0,0);
    Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.shadow_passes,1u);
    attr(camera,"fov","80");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.shadow_passes,1u);
    // the cube covers every direction: the same lamp behind the plane's centre, shadowing it from the other side
    attr(lamp,"position","-1 0 2");attr(caster,"position","-0.5 0 1");image=snapshot();
    pixel(image,64,64,0,0,0);pixel(image,76,64,92,0,0);
    // a directional and a point light share the scene's shadow slots
    DomElement* sun=element("light",root);attr(sun,"type","directional");attr(sun,"position","0 0 3");attr(sun,"intensity","0");attr(sun,"cast-shadow","true");
    pixel(snapshot(),64,64,0,0,0);
    attr(lamp,"shadow-map-size","2048");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"at most 1024"),nullptr);
}

TEST(Scene3dHdr, RadianceImagesDecodeFlatAndRunLengthScanlinesAsThreeJs) {
    HdrImage image;const char* error=nullptr;
    // two flat texels: RGBE (128, 64, 32, 129) is mantissa / 255 * 2^1; exponent 0 is black
    const char flat_header[]="#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n";
    uint8_t flat[sizeof(flat_header)-1+8];memcpy(flat,flat_header,sizeof(flat_header)-1);
    const uint8_t texels[]={128,64,32,129, 200,200,200,0};memcpy(flat+sizeof(flat_header)-1,texels,8);
    ASSERT_TRUE(hdr_read(flat,sizeof(flat),4096,&image,&error))<<error;
    EXPECT_EQ(image.width,2u);EXPECT_EQ(image.height,1u);
    EXPECT_FLOAT_EQ(image.pixels[0],256.f/255);EXPECT_FLOAT_EQ(image.pixels[1],128.f/255);EXPECT_FLOAT_EQ(image.pixels[2],64.f/255);
    EXPECT_EQ(image.pixels[3],0.f);hdr_image_release(&image);
    // an 8-texel scanline, each channel one run or literals; rows stay top to bottom
    const char rle_header[]="#?RGBE\n\n-Y 2 +X 8\n";
    const uint8_t rows[]={2,2,0,8, 136,10, 136,20, 4,1,2,3,4,132,5, 136,128,
                          2,2,0,8, 136,0, 136,0, 136,0, 136,0};
    uint8_t rle[sizeof(rle_header)-1+sizeof(rows)];memcpy(rle,rle_header,sizeof(rle_header)-1);memcpy(rle+sizeof(rle_header)-1,rows,sizeof(rows));
    ASSERT_TRUE(hdr_read(rle,sizeof(rle),4096,&image,&error))<<error;
    EXPECT_FLOAT_EQ(image.pixels[0],10.f/255);EXPECT_FLOAT_EQ(image.pixels[1],20.f/255);EXPECT_FLOAT_EQ(image.pixels[2],1.f/255);
    EXPECT_FLOAT_EQ(image.pixels[7*3+2],5.f/255);EXPECT_EQ(image.pixels[8*3],0.f);hdr_image_release(&image);
    // what the decoder refuses, and why
    // each sample counts its own bytes: texels may hold zeros
#define HDR_SAMPLE(text,reason) {text,sizeof(text)-1,reason}
    struct { const char* bytes; size_t length; const char* reason; } bad[]={
        HDR_SAMPLE("P6\n","not a Radiance"),HDR_SAMPLE("#?RADIANCE\nFORMAT=32-bit_rle_xyze\n\n-Y 1 +X 1\n\0\0\0\0","pixel format"),
        HDR_SAMPLE("#?RADIANCE\n\n+Y 1 +X 1\n\0\0\0\0","orientation"),HDR_SAMPLE("#?RADIANCE\n\n-Y 2 +X 1\n\1\1\1\1","truncated"),
        HDR_SAMPLE("#?RADIANCE\n\n-Y 1 +X 5000\n","dimensions"),HDR_SAMPLE("#?RADIANCE\n","header")};
#undef HDR_SAMPLE
    for (auto& b:bad) {
        EXPECT_FALSE(hdr_read((const uint8_t*)b.bytes,b.length,4096,&image,&error))<<b.reason;
        EXPECT_NE(strstr(error,b.reason),nullptr)<<error;EXPECT_EQ(image.pixels,nullptr);
    }
}

TEST_F(Scene3dTest, ImageEnvironmentsLoadOnceAndRejectContentOrMissingFiles) {
    DomElement* plane=mesh("plane","#ffffff","lambert");(void)plane;
    DomElement* studio=element("environment",root);attr(studio,"id","studio");attr(studio,"src","test/scene3d/assets/hdr/studio.hdr");
    attr(root,"environment","studio");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);
    // the studio lights the white plane from every side
    const uint8_t* p=(const uint8_t*)image->pixels+64*image->pitch+64*4;EXPECT_GT(p[0],40);EXPECT_EQ(p[3],255);
    Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.environment_builds,1u);
    attr(camera,"fov","70");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.environment_builds,1u);
    DomElement* extra=mesh("box","#ffffff","basic",studio);
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"holds no content"),nullptr);
    studio->remove_child(extra);attr(studio,"src","test/scene3d/assets/hdr/missing.hdr");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"cannot be read"),nullptr);
    attr(studio,"src","test/scene3d/assets/pbr/checker.png");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"not a Radiance"),nullptr);
}

TEST_F(Scene3dTest, PhysicsPosesSurviveCameraResizeAndGraphicsRecovery) {
    DomElement* config=element("physics",root);attr(config,"gravity","0 -1 0");attr(config,"state","paused");
    DomElement* body=element("rigid-body",root);attr(body,"id","falling");attr(body,"type","dynamic");attr(body,"position","0 1 0");
    DomElement* collider=element("collider",body);attr(collider,"id","falling-shape");attr(collider,"shape","box");attr(collider,"size","1 1 1");
    mesh("box","#ff0000","basic",body);ASSERT_NE(snapshot(),nullptr);
    Scene3dPhysics* physics=scene3d_physics(root);ASSERT_NE(physics,nullptr);PhysicsState result={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(physics,120,&result,&error));ASSERT_EQ(result.body_count,1u);EXPECT_EQ(result.tick,120u);
    EXPECT_NEAR(result.bodies[0].pose.position.y,1.0-121.0/240.0,1e-10);
    Scene3dStats before={};ASSERT_TRUE(scene3d_stats(root,&before));ASSERT_NE(snapshot(192,160),nullptr);
    Scene3dStats after={};ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.projection_generation,after.projection_generation);
    attr(camera,"fov","70");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics(root),physics);
    scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics(root),physics);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&result,&error));EXPECT_EQ(result.tick,120u);
}

TEST_F(Scene3dTest, CapsuleDescriptorEditsRetainNativeMotionAndRuntime) {
    auto* config=element("physics",root);attr(config,"gravity","0 0 0");attr(config,"timestep",".01");
    auto* body=element("rigid-body",root);attr(body,"id","capsule-body");attr(body,"type","dynamic");attr(body,"linear-velocity","1 0 0");
    auto* collider=element("collider",body);attr(collider,"id","capsule-shape");attr(collider,"shape","capsule");
    attr(collider,"radius",".5");attr(collider,"height","2");mesh("box","#ff0000","basic",body);ASSERT_NE(snapshot(),nullptr);
    auto* physics=scene3d_physics(root);auto* runtime=scene3d_runtime(root);PhysicsState result={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(physics,10,&result,&error));ASSERT_EQ(result.body_count,1u);double mass=result.bodies[0].mass;
    EXPECT_NEAR(result.bodies[0].pose.position.x,.1,1e-12);
    attr(collider,"height","4");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics(root),physics);EXPECT_EQ(scene3d_runtime(root),runtime);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&result,&error));EXPECT_EQ(result.tick,10u);EXPECT_GT(result.bodies[0].mass,mass);
    EXPECT_NEAR(result.bodies[0].pose.position.x,.1,1e-12);EXPECT_DOUBLE_EQ(result.bodies[0].velocity.x,1);
    Scene3dMatrix pose;ASSERT_TRUE(scene3d_physics_pose(physics,body,&pose));EXPECT_NEAR(pose.v[12],.1,1e-6);
}

TEST_F(Scene3dTest, ConvexEditsOwnGeometryRetainSleepingStateAndRejectInvalidClouds) {
    auto* config=element("physics",root);attr(config,"gravity","0 0 0");attr(config,"timestep",".01");
    auto* body=element("rigid-body",root);attr(body,"id","convex-body");attr(body,"type","dynamic");
    auto* collider=element("collider",body);attr(collider,"id","convex-shape");attr(collider,"shape","convex");
    const char* cube="-.5 -.5 -.5 .5 -.5 -.5 -.5 .5 -.5 .5 .5 -.5 -.5 -.5 .5 .5 -.5 .5 -.5 .5 .5 .5 .5 .5";
    attr(collider,"vertices",cube);mesh("box","#ff0000","basic",body);ASSERT_NE(snapshot(),nullptr);
    auto* physics=scene3d_physics(root);auto* runtime=scene3d_runtime(root);PhysicsState result={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(physics,100,&result,&error));ASSERT_TRUE(result.bodies[0].sleeping);
    for(unsigned i=0;i<3;i++) {
        attr(camera,"fov",i%2?"60":"70");ASSERT_NE(snapshot(),nullptr);
        ASSERT_TRUE(scene3d_physics_advance(physics,0,&result,&error));EXPECT_TRUE(result.bodies[0].sleeping);EXPECT_EQ(result.tick,100u);
    }
    attr(collider,"vertices","0 0 0 1 0 0 0 1 0 1 1 0");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_EQ(scene3d_physics(root),physics);ASSERT_TRUE(scene3d_physics_advance(physics,0,&result,&error));
    EXPECT_EQ(result.tick,100u);EXPECT_NEAR(result.bodies[0].mass,1,1e-12);
    attr(collider,"vertices","-1 -1 -1 1 -1 -1 -1 1 -1 1 1 -1 -1 -1 1 1 -1 1 -1 1 1 1 1 1");
    attr(body,"linear-velocity","1 0 0");ASSERT_NE(snapshot(),nullptr);
    EXPECT_EQ(scene3d_physics(root),physics);EXPECT_EQ(scene3d_runtime(root),runtime);
    ASSERT_TRUE(scene3d_physics_advance(physics,10,&result,&error));EXPECT_EQ(result.tick,110u);
    EXPECT_NEAR(result.bodies[0].mass,8,1e-12);EXPECT_NEAR(result.bodies[0].pose.position.x,.1,1e-12);
}

TEST_F(Scene3dTest, PhysicsRejectsUnimplementedCcdAndNonRigidBodyTransforms) {
    element("physics",root);DomElement* body=element("rigid-body",root);attr(body,"id","body");attr(body,"type","dynamic");
    DomElement* collider=element("collider",body);attr(collider,"id","shape");attr(collider,"shape","box");mesh("box","#ff0000","basic",body);
    attr(body,"ccd","true");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"CCD"),nullptr);
    attr(body,"ccd","false");attr(body,"scale","2 1 1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"rigid"),nullptr);
    attr(body,"scale","1 1 1");ASSERT_NE(snapshot(),nullptr);
    DomElement* track=element("keyframe-track",root);attr(track,"path","body.position");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"tick sampling"),nullptr);
}

TEST_F(Scene3dTest, RuntimeCoordinatesAnimationAndPhysicsOncePerHostSample) {
    auto* body=runtime_stage(true);ASSERT_NE(snapshot(),nullptr);
    auto* runtime=scene3d_runtime(root);ASSERT_NE(runtime,nullptr);
    auto* scheduler=doc.state->animation_scheduler;ASSERT_NE(scheduler,nullptr);EXPECT_EQ(scheduler->count,1);
    animation_scheduler_tick(scheduler,.025,nullptr);
    Scene3dRuntimeStats stats={};ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,2u);EXPECT_NEAR(stats.debt,.005,1e-12);
    auto* action=scene3d_animation_action(scene3d_animations(root),"move");ASSERT_NE(action,nullptr);EXPECT_NEAR(action->time,.02,1e-12);
    Scene3dMatrix pose;ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root),body,&pose));EXPECT_NEAR(pose.v[12],.02,1e-6);
    animation_scheduler_tick(scheduler,.025,nullptr);ASSERT_NE(snapshot(),nullptr);ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,2u);
    ASSERT_TRUE(scene3d_runtime_pause(runtime,true));EXPECT_EQ(scheduler->count,0);
    ASSERT_TRUE(scene3d_runtime_step(runtime,3));EXPECT_NEAR(action->time,.05,1e-12);
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root),body,&pose));EXPECT_NEAR(pose.v[12],.05,1e-6);
    ASSERT_TRUE(scene3d_runtime_time_scale(runtime,.5));ASSERT_TRUE(scene3d_runtime_pause(runtime,false));EXPECT_EQ(scheduler->count,1);
    animation_scheduler_tick(scheduler,.065,nullptr);ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,7u);
    EXPECT_NEAR(action->time,.07,1e-12);ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root),body,&pose));EXPECT_NEAR(pose.v[12],.07,1e-6);
    attr(camera,"fov","80");ASSERT_NE(snapshot(160,144),nullptr);scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);
    EXPECT_EQ(scene3d_runtime(root),runtime);ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,7u);
    scene3d_release_subtree(root);EXPECT_EQ(scene3d_runtime(root),nullptr);EXPECT_EQ(scheduler->count,0);
}

TEST_F(Scene3dTest, NativeCharacterAdapterCopiesRequestsAndCommitsOnlyAnUpcomingTarget) {
    auto* config=element("physics",root);attr(config,"gravity","0 0 0");attr(config,"timestep",".01");
    auto* body=element("rigid-body",root);attr(body,"id","walker");attr(body,"type","kinematic-position");attr(body,"position","0 2 0");
    auto* collider=element("collider",body);attr(collider,"id","capsule");attr(collider,"shape","capsule");attr(collider,"radius",".25");attr(collider,"height","1");mesh("box","#ff0000","basic",body);
    ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);PhysicsCharacterMove movement={};PhysicsCharacterProfile profile={};DomElement* owner=nullptr;PhysicsError error={};
    {
        struct Source {Pool* pool=pool_create();~Source(){pool_destroy(pool);}} source;ASSERT_NE(source.pool,nullptr);
        Input* input=Input::create(source.pool);ASSERT_NE(input,nullptr);MarkBuilder builder(input);
        Item request=builder.map().put("body","walker").put("skin",.01).put("max_slides",2).final();
        ASSERT_TRUE(scene3d_physics_character_configure(physics,request,&movement,&profile,&owner,&error))<<(error.message?error.message:"");
    }
    EXPECT_EQ(owner,body);EXPECT_EQ(movement.max_slides,2u);EXPECT_DOUBLE_EQ(movement.skin,.01);EXPECT_DOUBLE_EQ(profile.radius,.25);EXPECT_DOUBLE_EQ(profile.height,1);
    movement.displacement={1,0,0};PhysicsCharacterState moved={};ASSERT_TRUE(scene3d_physics_character_move(physics,&movement,&moved,&error));EXPECT_NEAR(moved.pose.position.x,1,1e-12);
    ASSERT_TRUE(scene3d_physics_character_profile(physics,movement.body,&profile,&error));EXPECT_DOUBLE_EQ(profile.pose.position.x,0);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),1));ASSERT_TRUE(scene3d_physics_character_profile(physics,movement.body,&profile,&error));EXPECT_NEAR(profile.pose.position.x,1,1e-12);
}

TEST_F(Scene3dTest, PhysicsWorldIdentitySurvivesTicksAndCameraEditsButInvalidatesDiscontinuousChanges) {
    auto* body=runtime_stage(false);ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);auto* runtime=scene3d_runtime(root);
    uint64_t initial=scene3d_physics_world_identity(physics);ASSERT_GT(initial,0u);ASSERT_TRUE(scene3d_runtime_step(runtime,2));EXPECT_EQ(scene3d_physics_world_identity(physics),initial);
    PhysicsState state={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));ASSERT_EQ(state.body_count,1u);
    PhysicsCommand command={};command.kind=PHYSICS_VELOCITY;command.body=state.bodies[0].id;command.value={2,0,0};ASSERT_TRUE(scene3d_physics_apply(physics,&command,1,&error));EXPECT_EQ(scene3d_physics_world_identity(physics),initial);
    command={};command.kind=PHYSICS_TELEPORT;command.body=state.bodies[0].id;command.pose=state.bodies[0].pose;command.pose.position.x=3;ASSERT_TRUE(scene3d_physics_apply(physics,&command,1,&error));
    uint64_t teleported=scene3d_physics_world_identity(physics);EXPECT_GT(teleported,initial);ASSERT_TRUE(scene3d_seek(root,0));EXPECT_GT(scene3d_physics_world_identity(physics),teleported);
    uint64_t reset=scene3d_physics_world_identity(physics);attr(body,"linear-damping",".2");ASSERT_TRUE(scene3d_runtime_step(runtime,1));uint64_t edited=scene3d_physics_world_identity(physics);EXPECT_GT(edited,reset);
    attr(camera,"fov","80");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics_world_identity(physics),edited);
    auto* collider=body->first_child->as_element();attr(collider,"size","-1 1 1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_EQ(scene3d_physics_world_identity(physics),edited);
    attr(collider,"size","1 1 1");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics_world_identity(physics),edited);
    scene3d_release_subtree(root);ASSERT_NE(snapshot(),nullptr);EXPECT_GT(scene3d_physics_world_identity(scene3d_physics(root)),edited);
}
TEST_F(Scene3dTest, RagdollReplayPublishesANewPhysicsWorldIdentityWithTheAdoptedState) {
    ragdoll_stage();ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);uint64_t first=scene3d_physics_world_identity(physics);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),1));EXPECT_EQ(scene3d_physics_world_identity(physics),first);
    ASSERT_TRUE(scene3d_seek(root,4));uint64_t replayed=scene3d_physics_world_identity(physics);EXPECT_GT(replayed,first);
    ASSERT_TRUE(scene3d_seek(root,4));EXPECT_GT(scene3d_physics_world_identity(physics),replayed);
}

TEST_F(Scene3dTest, NavigationStageReadsThePreviousWorldBeforeAnimationAndPhysics) {
    auto* body=runtime_stage(true);ASSERT_NE(snapshot(),nullptr);auto* runtime=scene3d_runtime(root);
    auto* action=scene3d_animation_action(scene3d_animations(root),"move");ASSERT_NE(action,nullptr);
    struct Probe {Scene3dPhysics* physics;DomElement* body;AnimationActionState* action;unsigned count;double positions[4],times[4];bool valid;};
    Probe probe={scene3d_physics(root),body,action,0,{},{},true};
    ASSERT_TRUE(scene3d_runtime_bind(runtime,SCENE3D_TICK_NAVIGATION,&probe,[](void* owner,double delta){
        auto& p=*(Probe*)owner;Scene3dMatrix pose;
        if(p.count>=4||fabs(delta-.01)>1e-12||!scene3d_physics_pose(p.physics,p.body,&pose)){p.valid=false;return SCENE3D_TICK_FAILED;}
        p.positions[p.count]=pose.v[12];p.times[p.count++]=p.action->time;return SCENE3D_TICK_ACTIVE;
    }));
    ASSERT_TRUE(scene3d_runtime_enable(runtime,SCENE3D_TICK_NAVIGATION,&probe,true));ASSERT_TRUE(scene3d_runtime_step(runtime,3));
    EXPECT_TRUE(probe.valid);ASSERT_EQ(probe.count,3u);
    for(unsigned i=0;i<3;i++){EXPECT_NEAR(probe.positions[i],i*.01,1e-6);EXPECT_NEAR(probe.times[i],i*.01,1e-12);}
    Scene3dMatrix pose;ASSERT_TRUE(scene3d_physics_pose(probe.physics,body,&pose));EXPECT_NEAR(pose.v[12],.03,1e-6);EXPECT_NEAR(action->time,.03,1e-12);
    scene3d_runtime_unbind(runtime,SCENE3D_TICK_NAVIGATION,&probe);
}
TEST_F(Scene3dTest, ActiveNavigationUsesFixedTicksWithoutAnEnabledPhysicsStage) {
    runtime_stage(false);ASSERT_NE(snapshot(),nullptr);auto* runtime=scene3d_runtime(root);
    struct Probe {unsigned count;double elapsed;};Probe probe={};
    ASSERT_TRUE(scene3d_runtime_bind(runtime,SCENE3D_TICK_NAVIGATION,&probe,[](void* owner,double delta){
        auto& p=*(Probe*)owner;p.count++;p.elapsed+=delta;return SCENE3D_TICK_ACTIVE;
    }));
    ASSERT_TRUE(scene3d_runtime_enable(runtime,SCENE3D_TICK_NAVIGATION,&probe,true));ASSERT_TRUE(scene3d_runtime_advance(runtime,.025));
    Scene3dRuntimeStats stats={};ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(probe.count,2u);EXPECT_NEAR(probe.elapsed,.02,1e-12);EXPECT_EQ(stats.ticks,2u);EXPECT_NEAR(stats.debt,.005,1e-12);
    auto* action=scene3d_animation_action(scene3d_animations(root),"move");ASSERT_NE(action,nullptr);EXPECT_NEAR(action->time,.02,1e-12);
    scene3d_runtime_unbind(runtime,SCENE3D_TICK_NAVIGATION,&probe);
}

struct Scene3dBatchProbe {
    Scene3dRuntime* runtime;
    unsigned released = 0, applied = 0, sampled = 0;
    double value = 0, seen[8] = {};
    bool reentrant_rejected = false;
    struct Payload {
        Scene3dBatchProbe* probe;
        double value;
        bool fail;
    };
    static Scene3dTickResult tick(void* owner, double) {
        auto* probe = (Scene3dBatchProbe*)owner;
        if (probe->sampled < 8) {
            probe->seen[probe->sampled++] = probe->value;
        }
        return SCENE3D_TICK_ACTIVE;
    }
    static const char* apply(void* owner, const void* opaque) {
        auto* probe = (Scene3dBatchProbe*)owner;
        const auto& payload = *(const Payload*)opaque;
        if (payload.fail) {
            return "probe rejects the whole payload";
        }
        probe->value = payload.value;
        probe->applied++;
        Scene3dCommandBatch invalid = {};
        probe->reentrant_rejected = !scene3d_runtime_submit(probe->runtime, invalid, nullptr);
        return nullptr;
    }
    static void release(void* opaque) {
        auto* payload = (Payload*)opaque;
        payload->probe->released++;
        mem_free(payload);
    }
    Scene3dCommandBatch batch(uint64_t sequence, uint64_t tick, double value, bool fail = false) {
        Scene3dRuntimeStats stats = {};
        EXPECT_TRUE(scene3d_runtime_stats(runtime, &stats));
        Scene3dCommandBatch batch = {};
        batch.session = stats.session;
        batch.generation = stats.generation;
        batch.service_generation = stats.service_generations[SCENE3D_TICK_NAVIGATION];
        batch.sequence = sequence;
        batch.tick = tick;
        batch.phase = SCENE3D_TICK_NAVIGATION;
        batch.payload = mem_calloc(1, sizeof(Payload), MEM_CAT_RENDER);
        if (batch.payload) {
            *(Payload*)batch.payload = {this, value, fail};
        }
        batch.release = release;
        return batch;
    }
};

TEST_F(Scene3dTest, CommandBatchesApplyAtTheirTargetTickBeforeConsumersAndReleaseTheirCopiedPayloads) {
    Scene3dNavigationOwner owner;
    owner.runtime = scene3d_runtime_create(root);
    ASSERT_NE(owner.runtime, nullptr);
    Scene3dBatchProbe probe = {owner.runtime};
    ASSERT_TRUE(scene3d_runtime_bind(owner.runtime, SCENE3D_TICK_NAVIGATION, &probe, Scene3dBatchProbe::tick));
    ASSERT_TRUE(
        scene3d_runtime_bind_commands(owner.runtime, SCENE3D_TICK_NAVIGATION, &probe, Scene3dBatchProbe::apply));
    auto later = probe.batch(1, 3, 30);
    auto earlier = probe.batch(2, 1, 10);
    ASSERT_TRUE(scene3d_runtime_submit(owner.runtime, later, nullptr));
    ASSERT_TRUE(scene3d_runtime_submit(owner.runtime, earlier, nullptr));
    EXPECT_EQ(probe.applied, 0u);
    ASSERT_TRUE(scene3d_runtime_step(owner.runtime, 3));
    ASSERT_EQ(probe.sampled, 3u);
    EXPECT_DOUBLE_EQ(probe.seen[0], 10);
    EXPECT_DOUBLE_EQ(probe.seen[1], 10);
    EXPECT_DOUBLE_EQ(probe.seen[2], 30);
    EXPECT_EQ(probe.released, 2u);
    EXPECT_TRUE(probe.reentrant_rejected);
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(owner.runtime, &stats));
    EXPECT_EQ(stats.commands_applied, 2u);
    EXPECT_EQ(stats.pending_commands, 0u);
    EXPECT_EQ(stats.last_command_sequence, 1u);
    EXPECT_EQ(stats.command_sequence, 2u);
    scene3d_runtime_unbind(owner.runtime, SCENE3D_TICK_NAVIGATION, &probe);
}

TEST_F(Scene3dTest, CommandBatchesRejectDuplicatesLateOrForeignTicketsAndKeepRejectedSubmissionOwnership) {
    Scene3dNavigationOwner owner;
    owner.runtime = scene3d_runtime_create(root);
    ASSERT_NE(owner.runtime, nullptr);
    Scene3dBatchProbe probe = {owner.runtime};
    ASSERT_TRUE(scene3d_runtime_bind(owner.runtime, SCENE3D_TICK_NAVIGATION, &probe, Scene3dBatchProbe::tick));
    ASSERT_TRUE(
        scene3d_runtime_bind_commands(owner.runtime, SCENE3D_TICK_NAVIGATION, &probe, Scene3dBatchProbe::apply));
    auto first = probe.batch(1, 1, 10);
    ASSERT_TRUE(scene3d_runtime_submit(owner.runtime, first, nullptr));
    auto duplicate = probe.batch(1, 2, 20);
    EXPECT_FALSE(scene3d_runtime_submit(owner.runtime, duplicate, nullptr));
    EXPECT_EQ(probe.released, 0u);
    duplicate.release(duplicate.payload);
    auto late = probe.batch(2, 0, 20);
    EXPECT_FALSE(scene3d_runtime_submit(owner.runtime, late, nullptr));
    late.release(late.payload);
    auto foreign = probe.batch(2, 2, 20);
    foreign.session++;
    EXPECT_FALSE(scene3d_runtime_submit(owner.runtime, foreign, nullptr));
    foreign.release(foreign.payload);
    auto failed = probe.batch(2, 2, 20, true);
    ASSERT_TRUE(scene3d_runtime_submit(owner.runtime, failed, nullptr));
    ASSERT_TRUE(scene3d_runtime_step(owner.runtime, 2));
    EXPECT_EQ(probe.applied, 1u);
    EXPECT_DOUBLE_EQ(probe.value, 10);
    EXPECT_EQ(probe.released, 5u);
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(owner.runtime, &stats));
    EXPECT_FALSE(stats.faulted);
    EXPECT_EQ(stats.commands_rejected, 1u);
    EXPECT_FALSE(stats.last_command_applied);
    EXPECT_STREQ(stats.command_diagnostic, "probe rejects the whole payload");
    scene3d_runtime_unbind(owner.runtime, SCENE3D_TICK_NAVIGATION, &probe);
}

TEST_F(Scene3dTest, CommandBatchesInvalidateOnSourceChangeOrResetAndBoundPendingOwnership) {
    Scene3dNavigationOwner owner;
    owner.runtime = scene3d_runtime_create(root);
    ASSERT_NE(owner.runtime, nullptr);
    Scene3dBatchProbe probe = {owner.runtime};
    ASSERT_TRUE(scene3d_runtime_bind(owner.runtime, SCENE3D_TICK_NAVIGATION, &probe, Scene3dBatchProbe::tick));
    ASSERT_TRUE(
        scene3d_runtime_bind_commands(owner.runtime, SCENE3D_TICK_NAVIGATION, &probe, Scene3dBatchProbe::apply));
    for (unsigned i = 0; i < SCENE3D_COMMAND_BATCH_LIMIT; i++) {
        auto batch = probe.batch(i + 1, 10, i);
        ASSERT_TRUE(scene3d_runtime_submit(owner.runtime, batch, nullptr));
    }
    auto excess = probe.batch(33, 10, 33);
    EXPECT_FALSE(scene3d_runtime_submit(owner.runtime, excess, nullptr));
    excess.release(excess.payload);
    ASSERT_TRUE(scene3d_runtime_revise(owner.runtime, SCENE3D_TICK_NAVIGATION, &probe));
    EXPECT_EQ(probe.released, 33u);
    auto pending = probe.batch(33, 20, 20);
    ASSERT_TRUE(scene3d_runtime_submit(owner.runtime, pending, nullptr));
    ASSERT_TRUE(scene3d_runtime_pause(owner.runtime, true));
    ASSERT_TRUE(scene3d_runtime_reset_clock(owner.runtime, 5));
    EXPECT_EQ(probe.released, 34u);
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(owner.runtime, &stats));
    EXPECT_EQ(stats.pending_commands, 0u);
    EXPECT_EQ(stats.commands_rejected, 33u);
    auto final = probe.batch(34, 20, 20);
    ASSERT_TRUE(scene3d_runtime_submit(owner.runtime, final, nullptr));
    scene3d_runtime_destroy(owner.runtime);
    owner.runtime = nullptr;
    EXPECT_EQ(probe.released, 35u);
}

TEST_F(Scene3dTest, FixedTickAdmitsAuthoredPhysicsEditsBeforeAnyServiceSamples) {
    auto* body=runtime_stage(false);ASSERT_NE(snapshot(),nullptr);auto* runtime=scene3d_runtime(root);
    attr(body,"linear-velocity","2 0 0");ASSERT_TRUE(scene3d_runtime_step(runtime,1));
    Scene3dMatrix pose;ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root),body,&pose));EXPECT_NEAR(pose.v[12],.02,1e-6);
    Scene3dRuntimeStats stats={};ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,1u);
}
TEST_F(Scene3dTest, FailedTickAdmissionKeepsClockAndWorldAvailableForRepair) {
    auto* body=runtime_stage(false);ASSERT_NE(snapshot(),nullptr);auto* runtime=scene3d_runtime(root);auto* physics=scene3d_physics(root);
    auto* collider=body->first_child->as_element();attr(collider,"size","-1 1 1");EXPECT_FALSE(scene3d_runtime_step(runtime,1));
    Scene3dMatrix pose;ASSERT_TRUE(scene3d_physics_pose(physics,body,&pose));EXPECT_FLOAT_EQ(pose.v[12],0);
    Scene3dRuntimeStats stats={};ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,0u);EXPECT_FALSE(stats.faulted);
    attr(collider,"size","1 1 1");ASSERT_TRUE(scene3d_runtime_step(runtime,1));EXPECT_EQ(scene3d_physics(root),physics);
    ASSERT_TRUE(scene3d_physics_pose(physics,body,&pose));EXPECT_NEAR(pose.v[12],.01,1e-6);ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,1u);
}

TEST_F(Scene3dTest, CoordinatedPhysicsBatchDefersOwnerReplacementToMainAdmission) {
    ragdoll_stage();ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);
    auto* extra=element("rigid-body",root);attr(extra,"id","added-body");attr(extra,"type","fixed");
    PhysicsState state={};PhysicsError error={};EXPECT_FALSE(scene3d_physics_advance(physics,1,&state,&error));
    EXPECT_NE(strstr(error.message?error.message:"","owned batch"),nullptr);EXPECT_EQ(state.tick,0u);EXPECT_EQ(state.body_count,2u);EXPECT_EQ(scene3d_physics(root),physics);
    ASSERT_NE(snapshot(),nullptr);physics=scene3d_physics(root);ASSERT_NE(physics,nullptr);
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));EXPECT_EQ(state.tick,1u);EXPECT_EQ(state.body_count,3u);
}

TEST_F(Scene3dTest, RuntimePreservesDebtBoundsWorkAndRejectsInvalidTime) {
    DomElement* config=nullptr;runtime_stage(true,"4",false,&config);
    ASSERT_NE(snapshot(),nullptr);auto* runtime=scene3d_runtime(root);ASSERT_NE(runtime,nullptr);
    ASSERT_TRUE(scene3d_runtime_advance(runtime,.1));Scene3dRuntimeStats stats={};ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));
    EXPECT_EQ(stats.ticks,4u);EXPECT_NEAR(stats.debt,.06,1e-12);
    attr(config,"max-substeps","2");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_runtime(root),runtime);
    ASSERT_TRUE(scene3d_runtime_advance(runtime,0));ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,4u);
    ASSERT_TRUE(scene3d_runtime_advance(runtime,.001));ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,6u);EXPECT_NEAR(stats.debt,.041,1e-12);
    EXPECT_FALSE(scene3d_runtime_advance(runtime,NAN));EXPECT_FALSE(scene3d_runtime_advance(runtime,-1));
    EXPECT_FALSE(scene3d_runtime_time_scale(runtime,INFINITY));EXPECT_FALSE(scene3d_runtime_configure(runtime,0,4));
    ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,6u);EXPECT_FALSE(stats.faulted);
    EXPECT_FALSE(scene3d_runtime_advance(runtime,3));ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_TRUE(stats.faulted);EXPECT_EQ(stats.ticks,6u);
    EXPECT_NE(strstr(scene3d_runtime_diagnostic(runtime),"debt"),nullptr);EXPECT_FALSE(scene3d_runtime_step(runtime,1));
}

TEST_F(Scene3dTest, RuntimeJoinsVisualSamplingToPhysicsAtTheNextFixedBoundary) {
    auto* body=runtime_stage(false);ASSERT_NE(snapshot(),nullptr);
    auto* runtime=scene3d_runtime(root);auto* scheduler=doc.state->animation_scheduler;
    auto* action=scene3d_animation_action(scene3d_animations(root),"move");ASSERT_NE(action,nullptr);
    animation_scheduler_tick(scheduler,.005,nullptr);EXPECT_NEAR(action->time,.005,1e-12);
    Scene3dRuntimeStats stats={};ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,0u);EXPECT_NEAR(stats.debt,.005,1e-12);
    ASSERT_TRUE(scene3d_physics_play(scene3d_physics(root),true));EXPECT_EQ(scheduler->count,1);
    animation_scheduler_tick(scheduler,.01,nullptr);EXPECT_NEAR(action->time,.01,1e-12);
    Scene3dMatrix pose;ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root),body,&pose));EXPECT_NEAR(pose.v[12],.01,1e-6);
    ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,1u);EXPECT_NEAR(stats.debt,0,1e-12);
    ASSERT_TRUE(scene3d_runtime_step(runtime,1));EXPECT_NEAR(action->time,.02,1e-12);
    ASSERT_TRUE(scene3d_physics_seek(scene3d_physics(root),0));ASSERT_TRUE(scene3d_animation_seek(scene3d_animations(root),0));
    ASSERT_TRUE(scene3d_runtime_reset_clock(runtime,0));ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root),body,&pose));EXPECT_FLOAT_EQ(pose.v[12],0);
    EXPECT_DOUBLE_EQ(action->time,0);ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,0u);EXPECT_TRUE(stats.paused);
}

TEST_F(Scene3dTest, PhysicsBatchFaultPublishesOnlyCompletedTicks) {
    DomElement* config=element("physics",root);attr(config,"gravity","0 0 0");attr(config,"timestep","0.75");
    DomElement* body=element("rigid-body",root);attr(body,"id","fast");attr(body,"type","dynamic");attr(body,"linear-velocity","1e308 0 0");
    DomElement* collider=element("collider",body);attr(collider,"id","shape");attr(collider,"shape","sphere");
    mesh("box","#ff0000","basic",body);ASSERT_NE(snapshot(),nullptr);
    PhysicsState result={};PhysicsError error={};
    EXPECT_FALSE(scene3d_physics_advance(scene3d_physics(root),3,&result,&error));
    ASSERT_EQ(result.tick,2u);ASSERT_EQ(result.body_count,1u);
    EXPECT_DOUBLE_EQ(result.bodies[0].pose.position.x,1.5e308);
}

TEST_F(Scene3dTest, PhysicsRenderRotationMatchesColliderAxes) {
    DomElement* config=element("physics",root);attr(config,"gravity","0 0 0");
    DomElement* body=element("rigid-body",root);attr(body,"id","rotating");attr(body,"type","dynamic");
    attr(body,"rotation","0 0 -0.12");attr(body,"position","0 1 0");attr(body,"angular-velocity","0 1 0");
    DomElement* collider=element("collider",body);attr(collider,"id","shape");attr(collider,"shape","box");
    mesh("box","#ff0000","basic",body);ASSERT_NE(snapshot(),nullptr);
    auto* physics=scene3d_physics(root);PhysicsState state={};PhysicsError error={};
    for(unsigned sample=0;sample<2;sample++) {
        ASSERT_TRUE(scene3d_physics_advance(physics,sample?60:0,&state,&error));Scene3dMatrix rendered;
        ASSERT_TRUE(scene3d_physics_pose(physics,body,&rendered));
        // compare rendered axes to the independent vector rotation used by native collision detection.
        for(unsigned axis=0;axis<3;axis++) {
            PhysicsVec point=pbase(axis),expected=padd(state.bodies[0].pose.position,prot(state.bodies[0].pose.rotation,point));
            Scene3dVec actual=scene3d_point(rendered,{(float)point.x,(float)point.y,(float)point.z});
            EXPECT_NEAR(actual.x,expected.x,1e-6);EXPECT_NEAR(actual.y,expected.y,1e-6);EXPECT_NEAR(actual.z,expected.z,1e-6);
        }
    }
}

TEST_F(Scene3dTest, DepthOnlyOccluderPreservesBackgroundAndHidesRearGeometry) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    attr(root,"background","#ffffff");
    DomElement* occluder=mesh();
    DomElement* material=occluder->last_child->as_element();
    attr(material,"depth_only","true");
    DomElement* rear=mesh("plane","#0000ff");attr(rear,"position","0 0 -1");
    pixel(snapshot(),64,64,255,255,255);
    attr(rear,"position","0 0 1");
    pixel(snapshot(),64,64,0,0,255);
    attr(material,"transparent","true");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
}

TEST_F(Scene3dTest, SvgExportEmbedsScenePixelsAndRejectsInvalidScene) {
    ASSERT_NE(load_page("test/scene3d/mixed.html"),nullptr);
    lam::Temp<char> svg(render_view_tree_to_svg(&ui,page->view_tree->root,320,240,nullptr,1));
    ASSERT_NE(svg.get(),nullptr);
    EXPECT_NE(strstr(svg.get(),"data:image/png;base64,"),nullptr);
    ASSERT_FALSE(ui.render_failed);
    DomElement* scene=dom_find_element_by_id(page->root->as_element(),"viewport");
    ASSERT_NE(scene,nullptr);
    ASSERT_TRUE(scene->set_attribute("camera","absent-camera"));mutated(scene);
    lam::Temp<char> invalid(render_view_tree_to_svg(&ui,page->view_tree->root,320,240,nullptr,1));
    EXPECT_EQ(invalid.get(),nullptr);EXPECT_TRUE(ui.render_failed);
}

struct ScriptResourceRetirementProbe : DomDocumentResourceData {
    RootVector roots;
    bool* released;
    uint64_t* released_generation;
};

static void script_resource_retirement_probe_destroy(DomDocumentResourceData* data) {
    auto* probe = (ScriptResourceRetirementProbe*)data;
    *probe->released_generation = heap_generation_for(probe->roots.owner);
    *probe->released = true;
    root_vector_destroy(&probe->roots);
    mem_free(probe);
}

TEST_F(Scene3dTest, NativeDocumentRootsDoNotBorrowAnotherDocumentsEvaluator) {
    ASSERT_NE(load_page("test/demo/js/scene3d/shared-animation.html",500,720),nullptr);
    Runtime* runtime = page->js.runtime;
    ASSERT_NE(runtime,nullptr);
    Context* owner = (Context*)runtime_get_eval_context(runtime);
    ASSERT_EQ(radiant_dom_resource_owner(page),owner);
    EXPECT_EQ(radiant_dom_resource_owner(nullptr),nullptr);
    EXPECT_EQ(radiant_dom_resource_owner(&doc),nullptr);
    ASSERT_TRUE(radiant_history_initialize(&doc));
    EXPECT_EQ(radiant_history_length(&doc),1);
    for (auto* resource = doc.resources.get(); resource; resource = resource->next)
        EXPECT_EQ(resource->runtime_owner,nullptr);

    // script bootstrap binds its own runtime before publishing the JS alias.
    page->js.runtime = nullptr;
    Context* bootstrap_owner = radiant_dom_resource_owner(page);
    page->js.runtime = runtime;
    EXPECT_EQ(bootstrap_owner,owner);
    script_runner_cleanup_js_state(page);
    EXPECT_EQ(radiant_history_length(&doc),1);
    EXPECT_EQ(radiant_history_state(&doc).item,ItemNull.item);
}

TEST_F(Scene3dTest, NativeAnimationRootsRetireBeforeStandaloneJsRuntime) {
    ASSERT_NE(load_page("test/demo/js/scene3d/shared-animation.html",500,720),nullptr);
    Runtime* runtime = page->js.runtime;
    ASSERT_NE(runtime,nullptr);
    ASSERT_NE(runtime,page->lambda_runtime);
    Context* owner = (Context*)runtime_get_eval_context(runtime);
    uint64_t generation = heap_generation_for(owner);
    ASSERT_NE(generation,0u);
    bool animation_resources = false;
    for (auto* resource = page->resources.get(); resource; resource = resource->next)
        animation_resources |= resource->runtime_owner == owner;
    ASSERT_TRUE(animation_resources);
    ASSERT_FALSE(item_is_error(run_js("history.pushState({tag:'retained'},'', '#retained')")));
    int history_length = radiant_history_length(page);
    ASSERT_GT(history_length,1);
    DomElement* input_element = DomElement::create(page,"input",nullptr);
    ASSERT_NE(input_element,nullptr);
    ASSERT_TRUE(page->root->as_element()->append_child(input_element));
    radiant_input_set_live_value(input_element,"native text survives");
    radiant_input_set_files(input_element,js_new_object());
    ASSERT_NE(radiant_input_files(input_element).item,ItemNull.item);
    DomElement* files_first = DomElement::create(page,"input",nullptr);
    ASSERT_NE(files_first,nullptr);
    ASSERT_TRUE(page->root->as_element()->append_child(files_first));
    EXPECT_EQ(radiant_input_peek_live_value(files_first),nullptr);
    EXPECT_EQ(radiant_input_files(files_first).item,ItemNull.item);
    EXPECT_STREQ(radiant_input_peek_live_value(files_first),"");
    Item blob_url = run_js("URL.createObjectURL(new Blob(['a'], {type:'text/plain'}))");
    ASSERT_EQ(get_type_id(blob_url),LMD_TYPE_STRING);
    char* retained_blob_url = mem_strdup(it2s(blob_url)->chars,MEM_CAT_SYSTEM);
    ASSERT_NE(retained_blob_url,nullptr);
    EXPECT_STREQ(dom_blob_url_data_uri(page,retained_blob_url),"data:text/plain;base64,YQ==");
    state_set(page->state,input_element,"retained-script-value",js_new_object());
    ASSERT_NE(state_get(page->state,input_element,"retained-script-value").item,ItemNull.item);

    bool released = false;
    uint64_t released_generation = 0;
    auto* probe = (ScriptResourceRetirementProbe*)mem_calloc(1,sizeof(ScriptResourceRetirementProbe),MEM_CAT_LAYOUT);
    ASSERT_NE(probe,nullptr);
    probe->released = &released;
    probe->released_generation = &released_generation;
    root_vector_init(&probe->roots,owner,"scene3d teardown probe");
    ASSERT_TRUE(root_vector_push(&probe->roots,make_string_item("retained until owner teardown")));
    ASSERT_TRUE(dom_document_add_resource(page,probe,script_resource_retirement_probe_destroy,owner));

    script_runner_cleanup_js_state(page);
    EXPECT_TRUE(released);
    EXPECT_EQ(released_generation,generation);
    EXPECT_EQ(page->js.runtime,nullptr);
    EXPECT_EQ(context,nullptr);
    if (page->state_store) EXPECT_EQ(page->state_store->semantic_context,nullptr);
    EXPECT_EQ(state_get(page->state,input_element,"retained-script-value").item,ItemNull.item);
    EXPECT_EQ(radiant_history_length(page),history_length);
    EXPECT_EQ(radiant_history_state(page).item,ItemNull.item);
    EXPECT_STREQ(url_get_hash(page->url),"#retained");
    EXPECT_STREQ(radiant_input_live_value(input_element),"native text survives");
    EXPECT_EQ(radiant_input_files(input_element).item,ItemNull.item);
    EXPECT_STREQ(radiant_input_live_value(files_first),"");
    EXPECT_STREQ(dom_blob_url_data_uri(page,retained_blob_url),"data:text/plain;base64,YQ==");
    mem_free(retained_blob_url);
    for (auto* resource = page->resources.get(); resource; resource = resource->next)
        EXPECT_NE(resource->runtime_owner,owner);
    // a surviving document can still tick native timelines after its JS drivers retire.
    auto* scheduler = page->state->animation_scheduler;
    EXPECT_NE(scheduler,nullptr);
    if (scheduler) animation_scheduler_tick(scheduler,scheduler->current_time+.25,nullptr);
    script_runner_cleanup_js_state(page);
    free_document(page);
    page = nullptr;
    EXPECT_EQ(context,nullptr);
}


TEST_F(Scene3dTest, ShaderReflectionUniformsFailuresAndForeignGenerations) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    GLFWwindow* previous=glfwGetCurrentContext();
    NativeGlResource program=native_gl_program(graphics,
        "#version 330 core\nvoid main(){gl_Position=vec4(0,0,0,1);}",
        "#version 330 core\nuniform vec4 color;out vec4 result;void main(){result=color;}");
    ASSERT_NE(program.id,0u)<<native_gl_diagnostic(graphics);EXPECT_EQ(native_gl_uniform_count(graphics,program),1u);
    char name[128];unsigned type;int size;EXPECT_TRUE(native_gl_uniform_info(graphics,program,0,name,sizeof(name),&type,&size));EXPECT_STREQ(name,"color");
    NativeGlUniform uniform=native_gl_uniform(graphics,program,"color");float color[]={1,0,0,1};EXPECT_TRUE(native_gl_uniform_set(graphics,uniform,color,4));
    float invalid_color[]={NAN,0,0,1};EXPECT_FALSE(native_gl_uniform_set(graphics,uniform,invalid_color,4));
    EXPECT_NE(strstr(native_gl_diagnostic(graphics),"finite"),nullptr);
    EXPECT_EQ(native_gl_program(graphics,"invalid vertex source","invalid fragment source").id,0u);EXPECT_NE(native_gl_diagnostic(graphics)[0],0);
    EXPECT_EQ(native_gl_program(graphics,
        "#version 330 core\nout vec3 vary;void main(){vary=vec3(1);gl_Position=vec4(0,0,0,1);}",
        "#version 330 core\nin vec4 vary;out vec4 result;void main(){result=vary;}").id,0u);
    NativeGlContext* foreign=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(foreign,nullptr);
    EXPECT_FALSE(native_gl_valid(foreign,program,NATIVE_GL_PROGRAM));EXPECT_FALSE(native_gl_uniform_set(foreign,uniform,color,4));
    ASSERT_NE(native_gl_buffer(foreign,color,sizeof(color)).id,0u);
    ASSERT_NE(native_gl_buffer(foreign,color,sizeof(color)).id,0u);
    native_gl_lose(foreign);EXPECT_EQ(glfwGetCurrentContext(),previous);
    NativeGlStats lost_stats{};ASSERT_TRUE(native_gl_stats(foreign,&lost_stats));
    EXPECT_EQ(lost_stats.resources,0u);
    native_gl_destroy(foreign);EXPECT_EQ(glfwGetCurrentContext(),previous);
    native_gl_release(graphics,program);EXPECT_FALSE(native_gl_uniform_set(graphics,uniform,color,4));
    // just over the 512 MiB context budget: refused before the 16-byte source is read.
    EXPECT_EQ(native_gl_buffer(graphics,color,513u*1024u*1024u).id,0u);
    ASSERT_NE(native_gl_buffer(graphics,color,sizeof(color)).id,0u);
    ASSERT_NE(native_gl_buffer(graphics,color,sizeof(color)).id,0u);
    native_gl_destroy(graphics);EXPECT_EQ(glfwGetCurrentContext(),previous);
    EXPECT_EQ(native_gl_create(false,diagnostic,sizeof(diagnostic)),nullptr);
}
TEST_F(Scene3dTest, TextureResolutionCapBoundsMipBytesAndPreservesSourceAndOrientation) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    uint32_t pixels[16];for(unsigned i=0;i<16;i++) pixels[i]=i<8?0xff0000ff:0xffff0000;
    ImageSurface image={};image.width=4;image.height=4;image.pitch=16;image.pixels=pixels;image.alpha_mode=IMAGE_ALPHA_STRAIGHT;
    NativeGlSampler sampler;sampler.max_size=2;sampler.min_filter=0x2703;
    NativeGlResource texture=native_gl_texture(graphics,&image,sampler);ASSERT_NE(texture.id,0u)<<native_gl_diagnostic(graphics);
    NativeGlStats stats;ASSERT_TRUE(native_gl_stats(graphics,&stats));EXPECT_EQ(stats.allocated_bytes,20u);
    EXPECT_EQ(image.width,4);EXPECT_EQ(image.height,4);EXPECT_EQ(pixels[0],0xff0000ffu);EXPECT_EQ(pixels[15],0xffff0000u);
    NativeGlResource program=native_gl_program(graphics,
        "#version 330 core\nlayout(location=0) in vec2 p;out vec2 uv;void main(){uv=(p+1)*.5;gl_Position=vec4(p,0,1);}",
        "#version 330 core\nin vec2 uv;uniform sampler2D tex;out vec4 result;void main(){result=texture(tex,uv);}");
    float positions[]={-1,-1,1,-1,-1,1,-1,1,1,-1,1,1};
    NativeGlResource buffer=native_gl_buffer(graphics,positions,sizeof(positions));
    NativeGlAttribute attribute={buffer,0,2,2*sizeof(float),0,0};
    NativeGlResource vertices=native_gl_vertices(graphics,&attribute,1,{}),target=native_gl_target(graphics,32,32);
    const float clear[]={0,0,0,0};ASSERT_TRUE(native_gl_begin(graphics,target,clear));
    NativeGlDraw draw={program,vertices,6,1,false,false,0,false};draw.bindings[draw.binding_count++]={"tex",texture,NATIVE_GL_BIND_TEXTURE};
    ASSERT_TRUE(native_gl_draw(graphics,&draw));
    ImageSurface* capture=native_gl_snapshot(graphics,target);ASSERT_NE(capture,nullptr);
    pixel(capture,16,4,255,0,0);pixel(capture,16,27,0,0,255);image_surface_destroy(capture);
    native_gl_release(graphics,texture);sampler.max_size=0;EXPECT_EQ(native_gl_texture(graphics,&image,sampler).id,0u);
    native_gl_destroy(graphics);
}

// a full-target quad whose fragment shader sees uv in 0..1
static const char* quad_vertex="#version 330 core\nlayout(location=0) in vec2 p;out vec2 uv;void main(){uv=(p+1)*.5;gl_Position=vec4(p,0,1);}";
static NativeGlResource quad_vertices(NativeGlContext* graphics) {
    static const float positions[]={-1,-1,1,-1,-1,1,-1,1,1,-1,1,1};
    NativeGlResource buffer=native_gl_buffer(graphics,positions,sizeof(positions));
    NativeGlAttribute attribute={buffer,0,2,2*sizeof(float),0,0};
    return native_gl_vertices(graphics,&attribute,1,{});
}
static unsigned srgb_byte(float linear) {
    float v=linear<=.0031308f?linear*12.92f:1.055f*powf(linear,1/2.4f)-.055f;return (unsigned)lroundf(fminf(1,v)*255);
}

TEST_F(Scene3dTest, LinearDataTexturesSkipSrgbDecoding) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    uint32_t grey=0xff808080;ImageSurface image={};image.width=image.height=1;image.pitch=4;image.pixels=&grey;image.alpha_mode=IMAGE_ALPHA_STRAIGHT;
    NativeGlSampler data;data.srgb=false;
    NativeGlResource color=native_gl_texture(graphics,&image),linear=native_gl_texture(graphics,&image,data);
    ASSERT_NE(color.id,0u);ASSERT_NE(linear.id,0u);
    NativeGlResource program=native_gl_program(graphics,quad_vertex,
        "#version 330 core\nin vec2 uv;uniform sampler2D tex;out vec4 result;void main(){result=texture(tex,uv);}");
    NativeGlResource vertices=quad_vertices(graphics),target=native_gl_target(graphics,8,8);const float clear[]={0,0,0,0};
    for (NativeGlResource texture:{color,linear}) {
        ASSERT_TRUE(native_gl_begin(graphics,target,clear));
        NativeGlDraw draw={program,vertices,6,1,false,false,0,false};draw.bindings[draw.binding_count++]={"tex",texture,NATIVE_GL_BIND_TEXTURE};
        ASSERT_TRUE(native_gl_draw(graphics,&draw));
        ImageSurface* capture=native_gl_snapshot(graphics,target);
        // a color map round-trips its sRGB byte; a data map's byte is a linear value, so it is encoded once on output
        unsigned expected=texture.id==color.id?128:srgb_byte(128/255.0f);
        pixel(capture,4,4,expected,expected,expected,255,2);image_surface_destroy(capture);
    }
    native_gl_destroy(graphics);
}

TEST_F(Scene3dTest, SnapshotsPreserveEveryOpaqueSrgbByteAndPremultiplyTranslucentRows) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    NativeGlResource program=native_gl_program(graphics,quad_vertex,
        "#version 330 core\nout vec4 result;void main(){float x=floor(gl_FragCoord.x);"
        "vec3 s=vec3(x,255.-x,mod(x*17.,256.))/255.;"
        "vec3 linear=mix(s/12.92,pow((s+.055)/1.055,vec3(2.4)),step(vec3(.04045),s));"
        "float y=floor(gl_FragCoord.y);float a=y==0.?0.:y==1.?64./255.:y==2.?128./255.:1.;result=vec4(linear*a,a);}");
    ASSERT_NE(program.id,0u)<<native_gl_diagnostic(graphics);
    NativeGlResource vertices=quad_vertices(graphics),target=native_gl_target(graphics,256,4);const float clear[]={0,0,0,0};
    ASSERT_TRUE(native_gl_begin(graphics,target,clear));NativeGlDraw draw={program,vertices,6,1,false,false,0,false};
    ASSERT_TRUE(native_gl_draw(graphics,&draw));ImageSurface* capture=native_gl_snapshot(graphics,target);ASSERT_NE(capture,nullptr);
    const unsigned alpha[]={255,128,64,0};
    for(unsigned y=0;y<4;y++) for(unsigned x=0;x<256;x++)
        pixel(capture,x,y,(x*alpha[y]+127)/255,((255-x)*alpha[y]+127)/255,
            (((x*17)%256)*alpha[y]+127)/255,alpha[y],alpha[y]==255?0:2);
    image_surface_destroy(capture);native_gl_destroy(graphics);
}

TEST_F(Scene3dTest, DrawBindingsAssignUnitsByNameAndRejectMismatches) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    uint32_t red=0xff0000ff,blue=0xffff0000;ImageSurface image={};image.width=image.height=1;image.pitch=4;image.alpha_mode=IMAGE_ALPHA_STRAIGHT;
    image.pixels=&red;NativeGlResource left=native_gl_texture(graphics,&image);
    image.pixels=&blue;NativeGlResource right=native_gl_texture(graphics,&image);
    NativeGlResource program=native_gl_program(graphics,quad_vertex,
        "#version 330 core\nin vec2 uv;uniform sampler2D left,right;out vec4 result;"
        "void main(){result=uv.x<.5?texture(left,uv):texture(right,uv);}");
    NativeGlResource vertices=quad_vertices(graphics),target=native_gl_target(graphics,16,16);const float clear[]={0,0,0,0};
    // either order gives the same picture: each sampler gets the unit of its own binding
    for (bool swapped:{false,true}) {
        ASSERT_TRUE(native_gl_begin(graphics,target,clear));
        NativeGlDraw draw={program,vertices,6,1,false,false,0,false};
        draw.bindings[draw.binding_count++]={swapped?"right":"left",swapped?right:left,NATIVE_GL_BIND_TEXTURE};
        draw.bindings[draw.binding_count++]={swapped?"left":"right",swapped?left:right,NATIVE_GL_BIND_TEXTURE};
        ASSERT_TRUE(native_gl_draw(graphics,&draw))<<native_gl_diagnostic(graphics);
        ImageSurface* capture=native_gl_snapshot(graphics,target);
        pixel(capture,3,8,255,0,0);pixel(capture,12,8,0,0,255);image_surface_destroy(capture);
    }
    NativeGlDraw draw={program,vertices,6,1,false,false,0,false};
    draw.bindings[draw.binding_count++]={nullptr,left,NATIVE_GL_BIND_TEXTURE};EXPECT_FALSE(native_gl_draw(graphics,&draw));
    draw.bindings[0]={"left",left,NATIVE_GL_BIND_CUBE};EXPECT_FALSE(native_gl_draw(graphics,&draw));
    draw.bindings[0]={"left",target,NATIVE_GL_BIND_SHADOW};EXPECT_FALSE(native_gl_draw(graphics,&draw));
    draw.bindings[0]={"left",left,NATIVE_GL_BIND_TEXTURE};draw.binding_count=NATIVE_GL_BINDING_LIMIT+1;EXPECT_FALSE(native_gl_draw(graphics,&draw));
    draw.binding_count=1;native_gl_release(graphics,left);EXPECT_FALSE(native_gl_draw(graphics,&draw));
    native_gl_destroy(graphics);
}

TEST_F(Scene3dTest, DepthTargetsCompareReadLitBeyondTheirEdgesAndStayOutOfSnapshots) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    NativeGlStats before,stats;ASSERT_TRUE(native_gl_stats(graphics,&before));
    NativeGlResource depth=native_gl_depth_target(graphics,64,false);ASSERT_NE(depth.id,0u)<<native_gl_diagnostic(graphics);
    ASSERT_TRUE(native_gl_stats(graphics,&stats));EXPECT_EQ(stats.allocated_bytes-before.allocated_bytes,64u*64u*4u);
    // the caster covers the left half of the map at depth 0.5
    NativeGlResource caster=native_gl_program(graphics,
        "#version 330 core\nlayout(location=0) in vec2 p;void main(){gl_Position=vec4(p.x*.5-.5,p.y,0,1);}",
        "#version 330 core\nout vec4 result;void main(){result=vec4(1);}");
    NativeGlResource vertices=quad_vertices(graphics);const float clear[]={0,0,0,0};
    ASSERT_TRUE(native_gl_begin_layer(graphics,depth,0,0,nullptr))<<native_gl_diagnostic(graphics);
    NativeGlDraw cast={caster,vertices,6,1,false,false,2,false};cast.depth_only=true;ASSERT_TRUE(native_gl_draw(graphics,&cast));
    // a pass may not sample the map it is drawing into
    NativeGlResource receiver=native_gl_program(graphics,quad_vertex,
        "#version 330 core\nin vec2 uv;uniform sampler2DShadow shadow;out vec4 result;"
        "void main(){result=vec4(vec3(texture(shadow,vec3(uv.x*1.5-.25,uv.y,.75))),1);}");
    NativeGlDraw receive={receiver,vertices,6,1,false,false,0,false};receive.bindings[receive.binding_count++]={"shadow",depth,NATIVE_GL_BIND_SHADOW};
    EXPECT_FALSE(native_gl_draw(graphics,&receive));
    NativeGlResource target=native_gl_target(graphics,64,8);ASSERT_TRUE(native_gl_begin(graphics,target,clear));
    ASSERT_TRUE(native_gl_draw(graphics,&receive))<<native_gl_diagnostic(graphics);
    ImageSurface* capture=native_gl_snapshot(graphics,target);
    // left of the map (border) lit, behind the caster dark, the cleared half lit, right of the map lit
    pixel(capture,2,4,255,255,255);pixel(capture,24,4,0,0,0);pixel(capture,40,4,255,255,255);pixel(capture,62,4,255,255,255);
    image_surface_destroy(capture);
    EXPECT_FALSE(native_gl_begin(graphics,depth,clear));EXPECT_TRUE(native_gl_begin_layer(graphics,depth,0,0,nullptr));
    EXPECT_EQ(native_gl_snapshot(graphics,depth),nullptr);EXPECT_FALSE(native_gl_begin_layer(graphics,depth,1,0,nullptr));
    EXPECT_FALSE(native_gl_begin_layer(graphics,depth,0,1,nullptr));
    NativeGlResource cube=native_gl_depth_target(graphics,32,true);ASSERT_NE(cube.id,0u)<<native_gl_diagnostic(graphics);
    for (unsigned face=0;face<6;face++) EXPECT_TRUE(native_gl_begin_layer(graphics,cube,face,0,nullptr))<<face;
    EXPECT_FALSE(native_gl_begin_layer(graphics,cube,6,0,nullptr));
    EXPECT_EQ(native_gl_depth_target(graphics,0,false).id,0u);EXPECT_EQ(native_gl_depth_target(graphics,4097,false).id,0u);
    EXPECT_EQ(native_gl_depth_target(graphics,2049,true).id,0u);
    ASSERT_TRUE(native_gl_stats(graphics,&before));native_gl_release(graphics,cube);native_gl_release(graphics,depth);
    ASSERT_TRUE(native_gl_stats(graphics,&stats));EXPECT_EQ(before.allocated_bytes-stats.allocated_bytes,32u*32u*4u*6u+64u*64u*4u);
    native_gl_destroy(graphics);
}

TEST_F(Scene3dTest, CubeTargetsKeepLinearHdrValuesPerFaceAndLevel) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    NativeGlStats before,stats;ASSERT_TRUE(native_gl_stats(graphics,&before));
    NativeGlResource cube=native_gl_cube_target(graphics,16,3);ASSERT_NE(cube.id,0u)<<native_gl_diagnostic(graphics);
    ASSERT_TRUE(native_gl_stats(graphics,&stats));EXPECT_EQ(stats.allocated_bytes-before.allocated_bytes,16u*16u*4u+(256u+64u+16u)*6u*8u);
    // red names the face and may exceed 1; green names the level
    for (unsigned level=0;level<3;level++) for (unsigned face=0;face<6;face++) {
        const float color[]={(face+1)*.5f,level*.25f,0,1};ASSERT_TRUE(native_gl_begin_layer(graphics,cube,face,level,color))<<face<<","<<level;
    }
    const float negative[]={-1,0,0,1};EXPECT_FALSE(native_gl_begin_layer(graphics,cube,0,0,negative));
    const float clear[]={0,0,0,0};EXPECT_FALSE(native_gl_begin_layer(graphics,cube,0,3,clear));EXPECT_FALSE(native_gl_begin_layer(graphics,cube,6,0,clear));
    EXPECT_FALSE(native_gl_begin(graphics,cube,clear));EXPECT_EQ(native_gl_snapshot(graphics,cube),nullptr);
    // pixel (face, level) of a 6x3 target looks along that face's axis at that level
    NativeGlResource program=native_gl_program(graphics,quad_vertex,
        "#version 330 core\nuniform samplerCube environment;out vec4 result;"
        "const vec3 axes[6]=vec3[6](vec3(1,0,0),vec3(-1,0,0),vec3(0,1,0),vec3(0,-1,0),vec3(0,0,1),vec3(0,0,-1));"
        "void main(){int face=int(gl_FragCoord.x),level=int(gl_FragCoord.y);"
        "vec4 c=textureLod(environment,axes[face],float(level));result=vec4(c.r/4.,c.g,0,1);}");
    NativeGlResource vertices=quad_vertices(graphics),target=native_gl_target(graphics,6,3);ASSERT_TRUE(native_gl_begin(graphics,target,clear));
    NativeGlDraw draw={program,vertices,6,1,false,false,0,false};draw.bindings[draw.binding_count++]={"environment",cube,NATIVE_GL_BIND_CUBE};
    ASSERT_TRUE(native_gl_draw(graphics,&draw))<<native_gl_diagnostic(graphics);
    ImageSurface* capture=native_gl_snapshot(graphics,target);
    for (unsigned level=0;level<3;level++) for (unsigned face=0;face<6;face++)
        pixel(capture,face,2-level,srgb_byte((face+1)*.5f/4),srgb_byte(level*.25f),0,255,2);
    image_surface_destroy(capture);
    draw.bindings[0]={"environment",cube,NATIVE_GL_BIND_TEXTURE};EXPECT_FALSE(native_gl_draw(graphics,&draw));
    draw.bindings[0]={"environment",cube,NATIVE_GL_BIND_SHADOW};EXPECT_FALSE(native_gl_draw(graphics,&draw));
    EXPECT_EQ(native_gl_cube_target(graphics,16,6).id,0u);EXPECT_EQ(native_gl_cube_target(graphics,2049,1).id,0u);
    EXPECT_EQ(native_gl_cube_target(graphics,16,0).id,0u);
    ASSERT_TRUE(native_gl_stats(graphics,&before));native_gl_release(graphics,cube);ASSERT_TRUE(native_gl_stats(graphics,&stats));
    EXPECT_EQ(before.allocated_bytes-stats.allocated_bytes,16u*16u*4u+(256u+64u+16u)*6u*8u);EXPECT_EQ(before.resources-stats.resources,1u);
    native_gl_destroy(graphics);
}

TEST_F(Scene3dTest, FloatTargetTransfersPreserveSignedHdrValuesAndRejectInvalidRegions) {
    char diagnostic[256] = {};
    auto *graphics = native_gl_create(true, diagnostic, sizeof(diagnostic));
    ASSERT_NE(graphics, nullptr) << diagnostic;
    struct GraphicsOwner {
        NativeGlContext *value;
        ~GraphicsOwner() { native_gl_destroy(value); }
    } owner{graphics};
    auto target = native_gl_float_target(graphics, 4, 2, false, true);
    ASSERT_NE(target.id, 0u);
    float output[32] = {}, data[32];
    for (unsigned i = 0; i < 32; i++)
        data[i] = ((float)i - 16) * 123.125f;
    EXPECT_FALSE(native_gl_float_target_read(graphics, target, 0, 0, 4, 2, output, 32));
    ASSERT_TRUE(native_gl_float_target_update(graphics, target, data));
    ASSERT_TRUE(native_gl_float_target_read(graphics, target, 0, 0, 4, 2, output, 32));
    for (unsigned i = 0; i < 32; i++)
        EXPECT_FLOAT_EQ(data[i], output[i]);
    const float patch[] = {-9999.25f, .0001f, 42, -7};
    ASSERT_TRUE(native_gl_float_target_update_region(graphics, target, 2, 1, 1, 1, patch, 4));
    ASSERT_TRUE(native_gl_float_target_read(graphics, target, 0, 0, 4, 2, output, 32));
    for (unsigned i = 0; i < 32; i++)
        EXPECT_FLOAT_EQ(output[i], i >= 24 && i < 28 ? patch[i - 24] : data[i]);
    EXPECT_FALSE(native_gl_float_target_update_region(graphics, target, 4, 0, 1, 1, patch, 4));
    EXPECT_FALSE(native_gl_float_target_update_region(graphics, target, UINT_MAX, 0, 2, 1, patch, 4));
    EXPECT_FALSE(native_gl_float_target_update_region(graphics, target, 0, 0, 1, 1, patch, 3));
    EXPECT_FALSE(native_gl_float_target_read(graphics, target, 0, 1, 4, 2, output, 32));
    EXPECT_FALSE(native_gl_float_target_read(graphics, target, 0, 0, 4, 2, output, 31));
    auto bytes = native_gl_target(graphics, 4, 2, 1);
    EXPECT_FALSE(native_gl_float_target_read(graphics, bytes, 0, 0, 4, 2, output, 32));
    EXPECT_FALSE(native_gl_float_target_update_region(graphics, bytes, 0, 0, 1, 1, patch, 4));
}

TEST_F(Scene3dTest, FloatTargetsDrawRegionByRegionAndKeepHdrValues) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    NativeGlStats before,stats;ASSERT_TRUE(native_gl_stats(graphics,&before));
    NativeGlResource atlas=native_gl_float_target(graphics,8,4,true);ASSERT_NE(atlas.id,0u)<<native_gl_diagnostic(graphics);
    ASSERT_TRUE(native_gl_stats(graphics,&stats));EXPECT_EQ(stats.allocated_bytes-before.allocated_bytes,8u*4u*12u);
    // the left half clears to an HDR red; a draw into the right half stays inside its region
    const float black[]={0,0,0,1},hdr[]={2,0,0,1};
    ASSERT_TRUE(native_gl_begin_region(graphics,atlas,0,0,8,4,black));ASSERT_TRUE(native_gl_begin_region(graphics,atlas,0,0,4,4,hdr));
    NativeGlResource fill=native_gl_program(graphics,quad_vertex,"#version 330 core\nout vec4 result;void main(){result=vec4(0,.25,0,1);}");
    NativeGlResource vertices=quad_vertices(graphics);
    ASSERT_TRUE(native_gl_begin_region(graphics,atlas,4,0,4,4,nullptr));
    NativeGlDraw draw={fill,vertices,6,1,false,false,2,false};ASSERT_TRUE(native_gl_draw(graphics,&draw))<<native_gl_diagnostic(graphics);
    NativeGlResource program=native_gl_program(graphics,quad_vertex,
        "#version 330 core\nin vec2 uv;uniform sampler2D atlas;out vec4 result;void main(){vec4 c=texture(atlas,uv);result=vec4(c.r/4.,c.g,0,1);}");
    NativeGlDraw sample={program,vertices,6,1,false,false,0,false};sample.bindings[sample.binding_count++]={"atlas",atlas,NATIVE_GL_BIND_FLOAT};
    // a pass may not sample the atlas it is drawing into
    EXPECT_FALSE(native_gl_draw(graphics,&sample));
    NativeGlResource target=native_gl_target(graphics,8,4);const float clear[]={0,0,0,0};ASSERT_TRUE(native_gl_begin(graphics,target,clear));
    ASSERT_TRUE(native_gl_draw(graphics,&sample))<<native_gl_diagnostic(graphics);
    ImageSurface* capture=native_gl_snapshot(graphics,target);
    pixel(capture,1,2,srgb_byte(.5f),0,0,255,2);pixel(capture,6,2,0,srgb_byte(.25f),0,255,2);image_surface_destroy(capture);
    sample.bindings[0]={"atlas",atlas,NATIVE_GL_BIND_CUBE};EXPECT_FALSE(native_gl_draw(graphics,&sample));
    sample.bindings[0]={"atlas",target,NATIVE_GL_BIND_FLOAT};EXPECT_FALSE(native_gl_draw(graphics,&sample));
    const float negative[]={-1,0,0,1};
    EXPECT_FALSE(native_gl_begin_region(graphics,atlas,4,0,5,4,nullptr));EXPECT_FALSE(native_gl_begin_region(graphics,atlas,0,0,0,4,nullptr));
    EXPECT_FALSE(native_gl_begin_region(graphics,atlas,0,0,8,4,negative));EXPECT_FALSE(native_gl_begin_region(graphics,target,0,0,8,4,nullptr));
    EXPECT_FALSE(native_gl_begin(graphics,atlas,clear));EXPECT_FALSE(native_gl_begin_layer(graphics,atlas,0,0,clear));
    EXPECT_EQ(native_gl_snapshot(graphics,atlas),nullptr);
    EXPECT_EQ(native_gl_float_target(graphics,0,4,false).id,0u);EXPECT_EQ(native_gl_float_target(graphics,4097,4,false).id,0u);
    ASSERT_TRUE(native_gl_stats(graphics,&before));native_gl_release(graphics,atlas);ASSERT_TRUE(native_gl_stats(graphics,&stats));
    EXPECT_EQ(before.allocated_bytes-stats.allocated_bytes,8u*4u*12u);
    native_gl_destroy(graphics);
}

// SH12: one draw writes several exact float targets, output k into the k-th; none may be sampled meanwhile
TEST_F(Scene3dTest, RecordTargetsTakeEveryOutputOfOneDrawAndRejectFeedback) {
    char diagnostic[256] = {};
    auto *graphics = native_gl_create(true, diagnostic, sizeof(diagnostic));
    ASSERT_NE(graphics, nullptr) << diagnostic;
    struct GraphicsOwner {
        NativeGlContext *value;
        ~GraphicsOwner() { native_gl_destroy(value); }
    } owner{graphics};
    NativeGlResource records[3];
    for (auto &target : records) {
        target = native_gl_float_target(graphics, 4, 2, false, true);
        ASSERT_NE(target.id, 0u) << native_gl_diagnostic(graphics);
    }
    NativeGlResource vertices = quad_vertices(graphics);
    NativeGlResource joint = native_gl_program(graphics, quad_vertex,
        "#version 330 core\nlayout(location=0) out vec4 a;layout(location=1) out vec4 b;layout(location=2) out vec4 c;"
        "void main(){a=vec4(1,-2,3,-4);b=vec4(gl_FragCoord.xy,1000.5,0);c=vec4(-.125);}");
    ASSERT_NE(joint.id, 0u) << native_gl_diagnostic(graphics);
    ASSERT_TRUE(native_gl_begin_records(graphics, records, 3)) << native_gl_diagnostic(graphics);
    NativeGlDraw draw = {joint, vertices, 6, 1, false, false, 2, false};
    ASSERT_TRUE(native_gl_draw(graphics, &draw)) << native_gl_diagnostic(graphics);
    float output[32];
    const float first[] = {1, -2, 3, -4};
    ASSERT_TRUE(native_gl_float_target_read(graphics, records[0], 0, 0, 4, 2, output, 32));
    for (unsigned i = 0; i < 32; i++)
        EXPECT_FLOAT_EQ(output[i], first[i % 4]);
    ASSERT_TRUE(native_gl_float_target_read(graphics, records[1], 0, 0, 4, 2, output, 32));
    for (unsigned i = 0; i < 8; i++) {
        EXPECT_FLOAT_EQ(output[i * 4], i % 4 + .5f);
        EXPECT_FLOAT_EQ(output[i * 4 + 1], i / 4 + .5f);
        EXPECT_FLOAT_EQ(output[i * 4 + 2], 1000.5f);
    }
    ASSERT_TRUE(native_gl_float_target_read(graphics, records[2], 0, 0, 4, 2, output, 32));
    for (unsigned i = 0; i < 32; i++)
        EXPECT_FLOAT_EQ(output[i], -.125f);
    // every bound target counts as the draw's own, not only the first
    NativeGlResource feedback = native_gl_program(graphics, quad_vertex,
        "#version 330 core\nuniform sampler2D state;layout(location=0) out vec4 a;layout(location=1) out vec4 b;"
        "void main(){a=b=texelFetch(state,ivec2(gl_FragCoord.xy),0);}");
    NativeGlDraw sample = {feedback, vertices, 6, 1, false, false, 2, false};
    sample.bindings[sample.binding_count++] = {"state", records[1], NATIVE_GL_BIND_FLOAT};
    ASSERT_TRUE(native_gl_begin_records(graphics, records, 2));
    EXPECT_FALSE(native_gl_draw(graphics, &sample));
    // a target outside the set may be sampled: the two written records copy the third
    sample.bindings[0] = {"state", records[2], NATIVE_GL_BIND_FLOAT};
    ASSERT_TRUE(native_gl_draw(graphics, &sample)) << native_gl_diagnostic(graphics);
    ASSERT_TRUE(native_gl_float_target_read(graphics, records[1], 0, 0, 4, 2, output, 32));
    for (unsigned i = 0; i < 32; i++)
        EXPECT_FLOAT_EQ(output[i], -.125f);
    NativeGlResource repeated[] = {records[0], records[0]}, wide = native_gl_float_target(graphics, 8, 2, false, true);
    NativeGlResource mismatched[] = {records[0], wide}, bytes[] = {native_gl_target(graphics, 4, 2, 1)};
    EXPECT_FALSE(native_gl_begin_records(graphics, records, 0));
    EXPECT_FALSE(native_gl_begin_records(graphics, repeated, 2));
    EXPECT_FALSE(native_gl_begin_records(graphics, mismatched, 2));
    EXPECT_FALSE(native_gl_begin_records(graphics, bytes, 1));
    NativeGlResource five[] = {records[0], records[1], records[2], wide, bytes[0]};
    EXPECT_FALSE(native_gl_begin_records(graphics, five, 5));
    // releasing an attached target frees its storage; the remaining ones still draw together
    NativeGlStats before, after;
    ASSERT_TRUE(native_gl_stats(graphics, &before));
    native_gl_release(graphics, records[2]);
    ASSERT_TRUE(native_gl_stats(graphics, &after));
    EXPECT_EQ(before.allocated_bytes - after.allocated_bytes, 4u * 2u * 16u);
    NativeGlResource swapped[] = {records[1], records[0]};
    ASSERT_TRUE(native_gl_begin_records(graphics, swapped, 2)) << native_gl_diagnostic(graphics);
    NativeGlDraw again = {joint, vertices, 6, 1, false, false, 2, false};
    ASSERT_TRUE(native_gl_draw(graphics, &again)) << native_gl_diagnostic(graphics);
    ASSERT_TRUE(native_gl_float_target_read(graphics, records[1], 0, 0, 4, 2, output, 32));
    EXPECT_FLOAT_EQ(output[3], -4.0f);
}

TEST_F(Scene3dTest, MultisampledHdrTargetsResolveUnclippedRadianceAndRejectFeedback) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));
    ASSERT_NE(graphics,nullptr)<<diagnostic;
    NativeGlResource hdr=native_gl_target(graphics,8,4,4,true),output=native_gl_target(graphics,8,4,1);
    ASSERT_NE(hdr.id,0u);ASSERT_NE(output.id,0u);
    NativeGlResource program=native_gl_program(graphics,quad_vertex,
        "#version 330 core\nin vec2 uv;uniform sampler2D source;out vec4 result;"
        "void main(){result=vec4(texture(source,uv).rgb/4.,1.);}");
    NativeGlDraw sample={program,quad_vertices(graphics),6,1,false,false,2,false};
    sample.bindings[sample.binding_count++]={"source",hdr,NATIVE_GL_BIND_TARGET};
    const float clear[]={0,0,0,0},radiance[]={4,1,.25f,1};
    ASSERT_TRUE(native_gl_begin(graphics,hdr,radiance));
    EXPECT_EQ(native_gl_snapshot(graphics,hdr),nullptr);
    EXPECT_FALSE(native_gl_draw(graphics,&sample));
    ASSERT_TRUE(native_gl_begin(graphics,output,clear));ASSERT_TRUE(native_gl_draw(graphics,&sample));
    ImageSurface* image=native_gl_snapshot(graphics,output);
    pixel(image,4,2,255,srgb_byte(.25f),srgb_byte(.0625f));image_surface_destroy(image);
    // another producer frame invalidates the resolve, rather than sampling the prior frame.
    const float next[]={1,0,0,1};ASSERT_TRUE(native_gl_begin(graphics,hdr,next));
    ASSERT_TRUE(native_gl_begin(graphics,output,clear));ASSERT_TRUE(native_gl_draw(graphics,&sample));
    image=native_gl_snapshot(graphics,output);pixel(image,4,2,srgb_byte(.25f),0,0);image_surface_destroy(image);
    native_gl_release(graphics,hdr);EXPECT_FALSE(native_gl_draw(graphics,&sample));
    native_gl_destroy(graphics);
}

TEST_F(Scene3dTest, HdrOutputPreservesAlphaBackgroundAndSteadyResources) {
    DomElement* plane=mesh("plane","#ff0000");DomElement* material=plane->last_child->as_element();
    attr(material,"opacity","0.5");pixel(snapshot(),64,64,128,0,0,128);
    attr(root,"background","#00ff00");pixel(snapshot(),64,64,188,188,0);
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));
    for (unsigned i=0;i<100;i++) {
        attr(camera,"fov",i%2?"90":"91");ASSERT_NE(snapshot(),nullptr);
    }
    ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(before.projection_generation,after.projection_generation);
    EXPECT_EQ(before.graphics.resources,after.graphics.resources);
    EXPECT_EQ(before.graphics.allocated_bytes,after.graphics.allocated_bytes);
    EXPECT_EQ(after.snapshot_generation-before.snapshot_generation,100u);
    attr(material,"opacity","1");attr(material,"color","#000000");
    attr(material,"emissive","#ffffff");attr(material,"emissive-intensity","4");attr(root,"tone-mapping","neutral");
    pixel(snapshot(),64,64,253,253,253,255,2);
    // the final tone-map stage leaves the authored background in its display-color domain.
    pixel(snapshot(),0,0,0,255,0);
    scene3d_context_lost(root);pixel(snapshot(),64,64,253,253,253,255,2);
}

TEST_F(Scene3dTest, HdrOutputToneMapsEachCoveredSampleBeforeDisplayResolve) {
    DomElement* plane=mesh("plane","#fdfdfd");attr(plane,"rotation","0 0 0.3");
    attr(root,"background","#202428");ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);
    uint8_t expected[128*128*4];memcpy(expected,image->pixels,sizeof(expected));
    DomElement* material=plane->last_child->as_element();attr(material,"color","#000000");
    attr(material,"emissive","#ffffff");attr(material,"emissive-intensity","4");attr(root,"tone-mapping","neutral");
    image=snapshot();ASSERT_NE(image,nullptr);
    // resolving HDR coverage before nonlinear output conversion brightens silhouette pixels.
    for (unsigned i=0;i<sizeof(expected);i++)
        EXPECT_NEAR(((const uint8_t*)image->pixels)[i],expected[i],2)<<"byte "<<i;
}

TEST_F(Scene3dTest, BloomUsesUnclippedRadianceKeepsZeroIdentityAndRetainsTargets) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");attr(root,"background","#000000");
    DomElement* plane=mesh("plane","#000000");attr(plane->first_child->as_element(),"size","0.25 0.25 1");
    DomElement* material=plane->last_child->as_element();attr(material,"emissive","#ff0000");attr(material,"emissive-intensity","8");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);pixel(image,64,64,255,0,0);pixel(image,71,64,0,0,0);
    uint8_t expected[128*128*4];memcpy(expected,image->pixels,sizeof(expected));
    DomElement* chain=element("postprocessing",root),*bloom=element("effect",chain);
    attr(bloom,"type","bloom");attr(bloom,"strength","0");attr(bloom,"threshold","1");attr(bloom,"radius","4");
    image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(image->pixels,expected,sizeof(expected)),0);
    attr(bloom,"strength","1");image=snapshot();ASSERT_NE(image,nullptr);
    EXPECT_GT(((const uint8_t*)image->pixels)[64*image->pitch+71*4],0u);
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_EQ(before.postprocess_passes,4u);
    attr(bloom,"strength","2");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(before.graphics.resources,after.graphics.resources);EXPECT_EQ(before.graphics.allocated_bytes,after.graphics.allocated_bytes);
    EXPECT_EQ(after.postprocess_passes-before.postprocess_passes,4u);
    image=snapshot(128,128,2);ASSERT_NE(image,nullptr);EXPECT_EQ(image->width,256);
    EXPECT_GT(((const uint8_t*)image->pixels)[128*image->pitch+142*4],0u);
    for (unsigned i=0;i<100;i++) ASSERT_NE(snapshot(i%2?128:64,i%2?128:64),nullptr);
    ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(before.graphics.resources,after.graphics.resources);EXPECT_EQ(before.graphics.allocated_bytes,after.graphics.allocated_bytes);
    scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);
    attr(root,"background","transparent");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"opaque viewport"),nullptr);
}

TEST_F(Scene3dTest, LegacyShaderSourceCannotOptInThroughSceneAttributes) {
    attr(root,"trustedShaders","true");
    DomElement* material=mesh()->last_child->as_element();
    attr(material,"type","shader");
    attr(material,"vertex","void main(){gl_Position=vec4(position,1.0);}");
    attr(material,"fragment","void main(){fragment_color=vec4(1.0);}");
    for (auto kind : {DOM_PAGE_KIND_UNKNOWN, DOM_PAGE_KIND_GENERATED, DOM_PAGE_KIND_HTML}) {
        doc.page_kind=kind;
        mutated();
        EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
        EXPECT_NE(strstr(scene3d_diagnostic(root),"shader source execution is disabled"),nullptr);
    }
}

TEST_F(Scene3dTest, FxaaSmoothsShaderEdgesWithoutChangingFlatRegions) {
    doc.page_kind = DOM_PAGE_KIND_LAMBDA_SCRIPT;
    attr(camera,"type","orthographic");attr(camera,"view_height","2");attr(root,"background","#000000");
    DomElement* plane=mesh();attr(plane->first_child->as_element(),"size","4 4 1");
    DomElement* material=plane->last_child->as_element();attr(material,"type","shader");
    attr(material,"vertex","void main(){gl_Position=projection_matrix*view_matrix*model_matrix*vec4(position,1.0);}");
    attr(material,"fragment","void main(){float q=step(gl_FragCoord.x,gl_FragCoord.y);fragment_color=vec4(vec3(q),1.0);}");
    ASSERT_NE(snapshot(),nullptr);
    DomElement* chain=element("postprocessing",root),*fxaa=element("effect",chain);attr(fxaa,"type","fxaa");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);pixel(image,20,20,255,255,255);pixel(image,100,100,0,0,0);
    unsigned softened=0;for (unsigned i=0;i<128*128;i++) {
        unsigned red=((const uint8_t*)image->pixels)[i*4];if (red>0 && red<255) softened++;
    }
    EXPECT_GT(softened,100u);
    Scene3dStats stats;ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.postprocess_passes,1u);
}

TEST_F(Scene3dTest, CustomColorPassesRespectDomainsCacheProgramsAndReleaseTheirResources) {
    doc.page_kind = DOM_PAGE_KIND_LAMBDA_SCRIPT;
    attr(root,"background","#000000");mesh();
    DomElement* chain=element("postprocessing",root),*linear=element("effect",chain),*display=element("effect",chain);
    attr(linear,"type","shader");attr(linear,"fragment","void main(){fragment_color=texture(color_input,gl_FragCoord.xy/resolution).bgra;}");
    attr(display,"type","shader");attr(display,"domain","display");
    attr(display,"fragment","void main(){fragment_color=texture(color_input,gl_FragCoord.xy/resolution).gbra;}");
    pixel(snapshot(),64,64,0,255,0);
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_EQ(before.shader_links,2u);
    attr(camera,"fov","91");pixel(snapshot(),64,64,0,255,0);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(before.shader_links,after.shader_links);EXPECT_EQ(before.graphics.resources,after.graphics.resources);
    attr(display,"fragment","uniform float missing;void main(){fragment_color=texture(color_input,gl_FragCoord.xy/resolution)*missing;}");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"has no value"),nullptr);
    ASSERT_TRUE(scene3d_stats(root,&before));
    for (unsigned i=0;i<40;i++) {
        StrBuf* body=strbuf_new();strbuf_append_format(body,
            "uniform float missing%u;void main(){fragment_color=texture(color_input,gl_FragCoord.xy/resolution)*missing%u;}",i,i);
        attr(display,"fragment",body->str);strbuf_free(body);
        EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    }
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.graphics.resources,after.graphics.resources);
    attr(display,"fragment","void main(){fragment_color=texture(color_input,gl_FragCoord.xy/resolution).gbra;}");
    pixel(snapshot(),64,64,0,255,0);
    attr(linear,"domain","display");attr(display,"domain","linear");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"linear effects before"),nullptr);
    root->remove_child(chain);mutated();pixel(snapshot(),64,64,255,0,0);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(after.shader_programs,0u);EXPECT_LT(after.graphics.resources,before.graphics.resources);
}

TEST(Scene3dMath, DfgTableMatchesThreeJsSplitSumIntegration) {
    // {row (n·v), column (roughness), scale, bias} from the DATA table of Three.js r186 (three.module.js)
    const struct { unsigned row, col; float scale, bias; } three[]={
        {0,0,0.14709f,0.85205f},{4,8,0.76465f,0.06198f},{8,4,0.95947f,0.02449f},
        {12,12,0.59326f,0.00114f},{15,15,0.34521f,0.00007f},{2,14,0.70947f,0.02383f}};
    const float* table=scene3d_dfg_table();ASSERT_NE(table,nullptr);
    for (const auto& t:three) {
        const float* texel=table+(t.row*16+t.col)*4;
        EXPECT_NEAR(texel[0],t.scale,0.015f)<<t.row<<","<<t.col;EXPECT_NEAR(texel[1],t.bias,0.015f)<<t.row<<","<<t.col;
    }
    // a smooth surface seen head-on reflects all it can: scale + bias reaches 1
    EXPECT_NEAR(table[(15*16)*4]+table[(15*16)*4+1],1.0f,0.01f);
}

TEST_F(Scene3dTest, VertexOnlyBuffersDoNotRetainIndexShadows) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    float positions[]={0,0,0,1,0,0,0,1,0};
    NativeGlResource buffer=native_gl_buffer(graphics,positions,sizeof(positions),false);ASSERT_NE(buffer.id,0u);
    NativeGlStats stats;ASSERT_TRUE(native_gl_stats(graphics,&stats));EXPECT_EQ(stats.allocated_bytes,sizeof(positions));
    NativeGlAttribute attribute={buffer,0,3,3*sizeof(float),0,0};
    EXPECT_NE(native_gl_vertices(graphics,&attribute,1,{}).id,0u);
    EXPECT_EQ(native_gl_vertices(graphics,&attribute,1,buffer).id,0u);
    EXPECT_NE(strstr(native_gl_diagnostic(graphics),"validation data"),nullptr);
    native_gl_destroy(graphics);
}

TEST(Scene3dMath, ViewBoxRejectsNonfiniteNegativeAndTrailingComponents) {
    const char* invalid[]={"0 0 -1 1","0 0 1 -1","nan 0 1 1","0 0 inf 1","0 0 1 1 2","0 0 1 1junk"};
    for (const char* value:invalid) EXPECT_FALSE(svg_parse_viewbox(value).has_viewbox)<<value;
    EXPECT_TRUE(svg_parse_viewbox("0 0 0 1").has_viewbox);EXPECT_TRUE(svg_parse_viewbox("1, 2, 3, 4").has_viewbox);
}


TEST_F(Scene3dTest, BufferIndexAttributeInstanceAndStaleDependencyRangesAreRejected) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    NativeGlResource program=native_gl_program(graphics,"#version 330 core\nlayout(location=0) in vec3 p;void main(){gl_Position=vec4(p,1);}",
        "#version 330 core\nout vec4 result;void main(){result=vec4(1,0,0,1);}");
    const float positions[]={-1,-1,0,1,-1,0,0,1,0};const uint32_t indices[]={0,1,3};
    NativeGlResource buffer=native_gl_buffer(graphics,positions,sizeof(positions));
    NativeGlResource index=native_gl_buffer(graphics,indices,sizeof(indices));
    NativeGlAttribute attribute={buffer,0,3,3*sizeof(float),0,0};
    NativeGlResource vertices=native_gl_vertices(graphics,&attribute,1,index);
    NativeGlResource target=native_gl_target(graphics,32,32);const float clear[]={0,0,0,0};
    EXPECT_EQ(native_gl_snapshot(graphics,target),nullptr);ASSERT_TRUE(native_gl_begin(graphics,target,clear));
    NativeGlDraw draw={program,vertices,3,1,true,false,0,false};
    EXPECT_FALSE(native_gl_draw(graphics,&draw));draw.indexed=false;draw.count=4;EXPECT_FALSE(native_gl_draw(graphics,&draw));
    draw.count=3;EXPECT_TRUE(native_gl_draw(graphics,&draw));
    attribute.divisor=1;vertices=native_gl_vertices(graphics,&attribute,1,{});draw.vertices=vertices;draw.instances=4;
    EXPECT_FALSE(native_gl_draw(graphics,&draw));draw.instances=1;native_gl_release(graphics,buffer);EXPECT_FALSE(native_gl_draw(graphics,&draw));
    attribute.offset=sizeof(positions);EXPECT_EQ(native_gl_vertices(graphics,&attribute,1,{}).id,0u);
    native_gl_destroy(graphics);
}


TEST_F(Scene3dTest, RecomputedVariablesAndBackgroundUrlsKeepRetainedStorageBounded) {
    ASSERT_NE(load_page("test/demo/doom/tests/render/background-clip.html", 220, 100), nullptr);
    DomElement* element = dom_find_element_by_id(page->root->as_element(), "affine");
    ASSERT_NE(element, nullptr);
    LayoutContext layout = {};
    layout.doc = lam::up(page);
    layout.ui_context = lam::up(&ui);
    layout.pool = lam::up(page->view_tree->prop_pool.get());
    layout.view = lam::up(static_cast<View*>(element));
    layout.elmt = lam::up(element);
    const char* sources[] = {"--measured:12px", "width:calc(var(--measured) * 2)",
        "background-image:url('uv-grid.png')", "background-size:var(--measured) 24px"};
    CssDeclaration* declarations[4] = {};
    for (size_t i = 0; i < 4; i++) {
        declarations[i] = css_parse_declaration_text(sources[i], strlen(sources[i]), page->document_pool);
        ASSERT_NE(declarations[i], nullptr);
        resolve_css_property(declarations[i]->property_code, declarations[i], &layout);
    }
    const char* image = element->boundary()->background->image;
    ASSERT_NE(image, nullptr);
    size_t bytes_before = 0, count_before = 0;
    pool_get_stats(layout.pool, &bytes_before, &count_before);
    for (size_t repeat = 0; repeat < 32; repeat++) {
        for (size_t i = 1; i < 4; i++)
            resolve_css_property(declarations[i]->property_code, declarations[i], &layout);
        EXPECT_EQ(element->boundary()->background->image, image);
    }
    size_t bytes_after = 0, count_after = 0;
    pool_get_stats(layout.pool, &bytes_after, &count_after);
    // D5.5.1: temporary substitution trees cannot become retained view storage.
    EXPECT_EQ(bytes_after, bytes_before);
    EXPECT_EQ(count_after, count_before);
}

TEST_F(Scene3dTest, RepeatedFontResolutionDoesNotRetainLookupKeys) {
    FontContext* ctx = ui.font_ctx;
    ASSERT_NE(ctx, nullptr);
    FontStyleDesc style = {};
    style.family = "monospace, serif";
    style.size_px = 12;
    style.weight = FONT_WEIGHT_NORMAL;
    style.slant = FONT_SLANT_NORMAL;
    FontHandle* first = font_resolve(ctx, &style);
    ASSERT_NE(first, nullptr);
    font_handle_release(first);
    size_t warm = arena_total_used(ctx->arena);
    for (int i = 0; i < 4096; i++) {
        FontHandle* next = font_resolve(ctx, &style);
        EXPECT_EQ(next, first);
        if (next) font_handle_release(next);
    }
    EXPECT_EQ(arena_total_used(ctx->arena), warm);
}


TEST_F(Scene3dTest, CssCompositionAllocationFailurePreservesOwnershipAndRejectsPaint) {
    ASSERT_NE(load_page("test/demo/doom/tests/render/depth-order.html", 440, 200), nullptr);
    RenderProfiler profiler = {};
    RasterRenderContext context;
    RenderFrameScope frame(&context, &ui, page->view_tree, &profiler);
    Css3dPaintContext composition(&context, lam::view_require_block(page->view_tree->root));
    dl_fill_rect(frame.list(), 0.0f, 0.0f, 20.0f, 20.0f, Color{0xffffffff});
    composition.flush();
    int original_count = dl_item_count(frame.list());
    memtrack_fault_inject(0);
    bool success = composition.compose();
    memtrack_fault_clear();
    EXPECT_FALSE(success);
    EXPECT_EQ(dl_item_count(frame.list()), original_count);
    EXPECT_TRUE(dl_validate_or_log(frame.list(), "css3d rejected allocation"));
}

TEST_F(Scene3dTest, ProjectedClipBoundsLimitSamplingAndRestoreNestedScopes) {
    ASSERT_NE(load_page("test/demo/doom/tests/render/depth-order.html", 440, 200), nullptr);
    RenderProfiler profiler = {};
    RasterRenderContext context;
    RenderFrameScope frame(&context, &ui, page->view_tree, &profiler);
    Rect original = render_painter_projection_viewport(&context);
    RdtPath* rectangle = rdt_path_new();
    rdt_path_add_rect(rectangle, 20, 40, 100, 50, 0, 0);
    rc_push_clip(&context, rectangle, nullptr);
    Rect outer = render_painter_projection_viewport(&context);
    EXPECT_FLOAT_EQ(outer.x, 19); EXPECT_FLOAT_EQ(outer.y, 39);
    EXPECT_FLOAT_EQ(outer.width, 102); EXPECT_FLOAT_EQ(outer.height, 52);
    rc_push_clip(&context, rectangle, nullptr);
    rc_pop_clip(&context);
    EXPECT_FLOAT_EQ(render_painter_projection_viewport(&context).width, outer.width);
    rc_pop_clip(&context);
    rdt_path_free(rectangle);

    RdtPath* crossing = rdt_path_new();
    rdt_path_move_to(crossing, -2, 10); rdt_path_line_to(crossing, 2, 10);
    rdt_path_line_to(crossing, 2, 20); rdt_path_close(crossing);
    RdtMatrix transform = {1, 0, 0, 0, 1, 0, 1, 0, 1};
    rc_push_clip(&context, crossing, &transform);
    Rect clipped = render_painter_projection_viewport(&context);
    EXPECT_GT(clipped.width, 0); EXPECT_LT(clipped.width, 4);
    EXPECT_GT(clipped.height, 0); EXPECT_LT(clipped.height, 32);
    rc_pop_clip(&context);
    rdt_path_free(crossing);
    Rect restored = render_painter_projection_viewport(&context);
    EXPECT_FLOAT_EQ(restored.x, original.x); EXPECT_FLOAT_EQ(restored.y, original.y);
    EXPECT_FLOAT_EQ(restored.width, original.width); EXPECT_FLOAT_EQ(restored.height, original.height);
    EXPECT_TRUE(dl_validate_or_log(frame.list(), "projected clip bounds"));
}


class Scene3dGcTest : public Scene3dTest {
protected:
    Runtime runtime={};EvalContext evaluator={};Heap heap={};
    void SetUp() override {
        Scene3dTest::SetUp();heap.gc=gc_heap_create();ASSERT_NE(heap.gc,nullptr);
        evaluator.heap=&heap;runtime.eval_context=&evaluator;doc.lambda_runtime=&runtime;
    }
    void TearDown() override {
        dom_lifecycle_release_backing_roots(&doc);doc.lambda_runtime=nullptr;
        Scene3dTest::TearDown();gc_heap_destroy(heap.gc);
    }
};
TEST_F(Scene3dGcTest, TypedNumericGeometrySurvivesMovingGcAndProjectionRebuild) {
    Input* source_input=InputManager::create_input(nullptr);ASSERT_NE(source_input,nullptr);MarkBuilder builder(source_input);
    ArrayNum* positions=(ArrayNum*)gc_heap_calloc(heap.gc,sizeof(ArrayNum),LMD_TYPE_ARRAY_NUM);ASSERT_NE(positions,nullptr);
    positions->type_id=LMD_TYPE_ARRAY_NUM;positions->set_elem_type(ELEM_FLOAT64);
    positions->length=positions->capacity=9;positions->float_items=(double*)gc_data_alloc(heap.gc,9*sizeof(double));
    const double vertices[]={-1,-1,0,1,-1,0,0,1,0};memcpy(positions->float_items,vertices,sizeof(vertices));
    Item array;array.item=(uint64_t)positions;
    Item description=builder.element("geometry").attr("type",builder.createSymbolItem("buffer")).attr("positions",array).final();
    Element* original=description.element;Element* source=(Element*)gc_heap_calloc(heap.gc,sizeof(Element),LMD_TYPE_ELEMENT);
    ASSERT_NE(source,nullptr);*source=*original;
    source->data=gc_data_alloc(heap.gc,original->data_cap);memcpy(source->data,original->data,original->data_cap);
    DomElement* object=element("mesh",root);DomElement* geometry=DomElement::create(&doc,"geometry",source);
    ASSERT_NE(geometry,nullptr);ASSERT_TRUE(object->append_child(geometry));
    DomElement* material=element("material",object);attr(material,"type","basic");attr(material,"color","#ff0000");
    pixel(snapshot(),64,64,255,0,0);double* previous=positions->float_items;
    gc_collect(heap.gc,nullptr,0);EXPECT_NE(positions->float_items,previous);
    mutated();pixel(snapshot(),64,64,255,0,0);
    for (unsigned pass=0;pass<3;pass++) { gc_collect(heap.gc,nullptr,0);pixel(snapshot(128,128,pass%2+1),64*(pass%2+1),64*(pass%2+1),255,0,0); }
}


TEST(WebGlShaderTest, NormalizationPreservesCommentsConditionalsAndDesktopSource) {
    const char* es="// #version 999 in a comment\n#version 300 es\n#ifdef GL_ES\nprecision highp float;\n#endif\n#if __VERSION__ == 300\nout vec4 color;void main(){color=vec4(1); }\n#endif\n";
    char* adapted=native_gl_shader_source(es,true);ASSERT_NE(adapted,nullptr);
    EXPECT_NE(strstr(adapted,"// #version 999 in a comment"),nullptr);
    EXPECT_NE(strstr(adapted,"#version 330 core"),nullptr);EXPECT_NE(strstr(adapted,"#line 3"),nullptr);
    EXPECT_NE(strstr(adapted,"#ifdef RADIANT_WEBGL_ES"),nullptr);EXPECT_NE(strstr(adapted,"#if 300 == 300"),nullptr);
    EXPECT_EQ(strstr(adapted,"precision highp float"),nullptr);mem_free(adapted);
    const char* desktop="#version 330 core\nvoid main(){}";adapted=native_gl_shader_source(desktop,false);
    ASSERT_NE(adapted,nullptr);EXPECT_STREQ(adapted,desktop);mem_free(adapted);
}
TEST_F(Scene3dTest, Es100ShaderAndDefaultFramebufferResolvePreserveApplicationState) {
    char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    WebGlOptions options={true,true,true,true,true,false};ASSERT_TRUE(native_gl_webgl_init(graphics,32,32,&options));
    auto call=[&](WebGlOp op,double a=0,double b=0,double c=0,double d=0) {
        WebGlCommand command={};command.op=op;command.n[0]=a;command.n[1]=b;command.n[2]=c;command.n[3]=d;
        WebGlReply reply={};EXPECT_TRUE(native_gl_webgl_call(graphics,&command,&reply));return reply;
    };
    char* vertex=native_gl_shader_source("attribute vec3 p;void main(){gl_Position=vec4(p,1);}",false);
    char* fragment=native_gl_shader_source("precision mediump float;void main(){gl_FragColor=vec4(1);}",true);
    NativeGlResource program=native_gl_program(graphics,vertex,fragment);EXPECT_NE(program.id,0u)<<native_gl_diagnostic(graphics);
    mem_free(vertex);mem_free(fragment);native_gl_release(graphics,program);
    call(WEBGL_clearColor,0,1,0,1);call(WEBGL_clear,0x4000);
    call(WEBGL_stencilMaskSeparate,0x0404,0x12);call(WEBGL_stencilMaskSeparate,0x0405,0x34);
    call(WEBGL_scissor,0,0,1,1);call(WEBGL_enable,0x0C11);call(WEBGL_readBuffer,0);
    ImageSurface* image=native_gl_webgl_snapshot(graphics);ASSERT_NE(image,nullptr);pixel(image,16,16,0,255,0);
    EXPECT_EQ(call(WEBGL_getParameter,0x0C02).n[0],0);EXPECT_EQ(call(WEBGL_getParameter,0x0C11).n[0],1);
    EXPECT_EQ(native_gl_webgl_snapshot(graphics),nullptr);
    call(WEBGL_readBuffer,0x0405);
    uint8_t readback[4]={9,9,9,9};WebGlCommand command={};command.op=WEBGL_readPixels;
    command.n[2]=command.n[3]=1;command.n[4]=0x1908;command.n[5]=0x1401;command.data=readback;command.bytes=4;WebGlReply reply={};
    EXPECT_TRUE(native_gl_webgl_call(graphics,&command,&reply));EXPECT_EQ(readback[0],0);EXPECT_EQ(readback[1],0);EXPECT_EQ(readback[3],0);
    EXPECT_EQ(call(WEBGL_getParameter,0x0B98).n[0],0x12);EXPECT_EQ(call(WEBGL_getParameter,0x8CA5).n[0],0x34);
    pixel(image,16,16,0,255,0);EXPECT_EQ(call(WEBGL_getError).n[0],0);
    image_surface_destroy(image);native_gl_destroy(graphics);
}

// The GPU compositor samples a WebGL canvas's presented copy (Radiant_Design_GPU_Compositor §7): publishing
// consumes a frame by the drawing-buffer rules a snapshot follows, the copy keeps that frame after the buffer
// is discarded, and its deferred snapshot is normalized as a readback is.
TEST_F(Scene3dTest, WebGlPresentedCopyKeepsFrameUnderDrawingBufferRules) {
    for (bool premultiplied : {true, false}) {
        SCOPED_TRACE(premultiplied ? "premultiplied" : "straight alpha");
        char diagnostic[256];NativeGlContext* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));
        ASSERT_NE(graphics,nullptr)<<diagnostic;
        // alpha, no depth or stencil, no antialiasing, preserveDrawingBuffer false
        WebGlOptions options={true,false,false,false,premultiplied,false};
        ASSERT_TRUE(native_gl_webgl_init(graphics,8,4,&options));
        auto call=[&](WebGlOp op,double a=0,double b=0,double c=0,double d=0) {
            WebGlCommand command={};command.op=op;command.n[0]=a;command.n[1]=b;command.n[2]=c;command.n[3]=d;
            WebGlReply reply={};EXPECT_TRUE(native_gl_webgl_call(graphics,&command,&reply));return reply;
        };
        call(WEBGL_clearColor,1,.5,0,.5);call(WEBGL_clear,0x4000);
        ImageSurface* pending=native_gl_webgl_publish(graphics);ASSERT_NE(pending,nullptr);
        NativeGlResource copy=native_gl_webgl_presented(graphics);
        EXPECT_NE(copy.id,0u);EXPECT_NE(native_gl_publication(graphics,copy),0u);
        // the frame is consumed and the copy current: nothing to publish or read back
        EXPECT_EQ(native_gl_webgl_publish(graphics),nullptr);EXPECT_EQ(native_gl_webgl_snapshot(graphics),nullptr);
        // the next draw starts from a discarded buffer; the copy still holds the published frame
        call(WEBGL_scissor,0,0,1,1);call(WEBGL_enable,0x0C11);call(WEBGL_clearColor,0,0,1,1);call(WEBGL_clear,0x4000);
        ASSERT_TRUE(native_gl_webgl_snapshot_into(graphics,pending));
        if (premultiplied) pixel(pending,4,2,255,128,0,128);else pixel(pending,4,2,128,64,0,128);
        ImageSurface* next=native_gl_webgl_snapshot(graphics);ASSERT_NE(next,nullptr);
        pixel(next,4,2,0,0,0,0);pixel(next,0,3,0,0,255,255);
        // a readback leaves the copy behind the buffer until the next publication refreshes it
        EXPECT_EQ(native_gl_webgl_presented(graphics).id,0u);
        ImageSurface* refreshed=native_gl_webgl_publish(graphics);ASSERT_NE(refreshed,nullptr);
        EXPECT_EQ(native_gl_webgl_presented(graphics).id,copy.id);
        ASSERT_TRUE(native_gl_webgl_snapshot_into(graphics,refreshed));
        pixel(refreshed,4,2,0,0,0,0);pixel(refreshed,0,3,0,0,255,255);
        EXPECT_EQ(call(WEBGL_getError).n[0],0);
        image_surface_destroy(pending);image_surface_destroy(next);image_surface_destroy(refreshed);
        native_gl_destroy(graphics);
    }
}


TEST(AnimationCore, GltfHermiteUsesSegmentDurationAndNormalizesCubicQuaternions) {
    const double times[]={2,5},values[]={0,0},incoming[]={0,-2},outgoing[]={2,0};
    AnimationTrackView track={times,values,nullptr,incoming,outgoing,2,1,ANIMATION_NUMBER,ANIMATION_HERMITE};
    ASSERT_TRUE(animation_track_validate(track));double result[4]={};
    ASSERT_TRUE(animation_track_sample(track,3.5,result));EXPECT_DOUBLE_EQ(result[0],1.5);
    ASSERT_TRUE(animation_track_sample(track,2,result));EXPECT_DOUBLE_EQ(result[0],0);
    ASSERT_TRUE(animation_track_sample(track,5,result));EXPECT_DOUBLE_EQ(result[0],0);
    track.in_tangents=nullptr;EXPECT_FALSE(animation_track_validate(track));
    const double q[]={0,0,0,1,0,0,1,0},zero[8]={};
    track={times,q,nullptr,zero,zero,2,4,ANIMATION_QUATERNION,ANIMATION_HERMITE};
    ASSERT_TRUE(animation_track_validate(track));ASSERT_TRUE(animation_track_sample(track,3.5,result));
    EXPECT_NEAR(result[2],sqrt(.5),1e-12);EXPECT_NEAR(result[3],sqrt(.5),1e-12);
}

TEST_F(Scene3dTest, IndependentUvSetsAndAffineTransformsSelectExpectedTexels) {
    attr(camera,"type","orthographic");attr(camera,"view_height","2");
    DomElement* plane=buffer_quad(),*g=plane->first_child->as_element(),*m=plane->last_child->as_element();
    attr(g,"uvs",".25 .75 .25 .75 .25 .75 .25 .75");attr(g,"uvs1",".75 .75 .75 .75 .75 .75 .75 .75");
    DomElement* texture=map_texture("map","test/scene3d/assets/fidelity/colors.png");attr(m,"texture","map");attr(texture,"uv-set","0");
    pixel(snapshot(),64,64,255,0,0);attr(texture,"uv-set","1");pixel(snapshot(),64,64,0,255,0);
    attr(texture,"uv-set","0");attr(texture,"uv-transform","-1 0 1 0 1 0");pixel(snapshot(),64,64,0,255,0);
    attr(texture,"uv-transform","0 -1 1 1 0 0");pixel(snapshot(),64,64,0,0,255);
    attr(texture,"uv-set","1");attr(g,"uvs1","");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"absent texture coordinate"),nullptr);
    attr(g,"uvs1",".75 .75 .75 .75 .75 .75 .75 .75");ASSERT_NE(snapshot(),nullptr);
    attr(texture,"uv-set","2");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"uv-set 0 or 1"),nullptr);
}

TEST_F(Scene3dTest, OcclusionAndNormalMapsUseTheirOwnCoordinatesAndMirroredFrame) {
    attr(camera,"type","orthographic");attr(camera,"view_height","2");
    DomElement* plane=buffer_quad("standard"),*g=plane->first_child->as_element(),*m=plane->last_child->as_element();
    attr(g,"uvs",".75 .25 .75 .25 .75 .25 .75 .25");attr(g,"uvs1",".75 .75 .75 .75 .75 .75 .75 .75");
    DomElement* base=map_texture("base","test/scene3d/assets/fidelity/colors.png");attr(m,"texture","base");
    DomElement* ao=map_texture("ao","test/scene3d/assets/fidelity/colors.png");attr(m,"occlusion-texture","ao");
    DomElement* ambient=element("light",root);attr(ambient,"type","ambient");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);EXPECT_GT(((const uint8_t*)image->pixels)[64*image->pitch+64*4],200u);
    attr(ao,"uv-set","1");pixel(snapshot(),64,64,0,0,0);
    // the normal-map frame follows a mirrored map, even with an authored tangent for UV0.
    root->remove_child(ambient);attr(m,"occlusion-strength","0");attr(base,"uv-transform","0 0 .75 0 0 .25");
    attr(g,"uvs","0 0 1 0 1 1 0 1");attr(g,"tangents","1 0 0 1 1 0 0 1 1 0 0 1 1 0 0 1");
    DomElement* normal=map_texture("normal-map","test/scene3d/assets/fidelity/normal.png");attr(m,"normal-texture","normal-map");
    DomElement* sun=element("light",root);attr(sun,"type","directional");attr(sun,"position","1 0 1");
    image=snapshot();ASSERT_NE(image,nullptr);unsigned before=((const uint8_t*)image->pixels)[64*image->pitch+64*4];
    attr(normal,"uv-transform","-1 0 1 0 1 0");image=snapshot();ASSERT_NE(image,nullptr);
    unsigned after=((const uint8_t*)image->pixels)[64*image->pitch+64*4];EXPECT_GT(before,after+80);
    // equivalent transformed coordinates without authored tangents give the same visible frame.
    uint8_t expected[128*128*4];memcpy(expected,image->pixels,sizeof(expected));
    attr(normal,"uv-transform","1 0 0 0 1 0");attr(g,"uvs","1 0 0 0 0 1 1 1");attr(g,"tangents","");
    image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected,image->pixels,sizeof(expected)),0);
}

TEST_F(Scene3dTest, VertexAlphaCombinesWithFactorsBeforeMaskingAndKeepsOpaqueMode) {
    doc.page_kind = DOM_PAGE_KIND_LAMBDA_SCRIPT;
    attr(camera,"type","orthographic");attr(camera,"view_height","2");
    DomElement* plane=buffer_quad(),*g=plane->first_child->as_element(),*m=plane->last_child->as_element();
    attr(g,"colors","1 0 0 .5 1 0 0 .5 1 0 0 .5 1 0 0 .5");pixel(snapshot(),64,64,128,0,0,128);
    attr(m,"opacity",".5");pixel(snapshot(),64,64,64,0,0,64);
    attr(m,"alpha-mode","mask");attr(m,"alpha-cutoff",".4");pixel(snapshot(),64,64,0,0,0,0);
    attr(m,"alpha-cutoff",".2");pixel(snapshot(),64,64,255,0,0);
    attr(m,"alpha-mode","opaque");attr(m,"opacity","0");pixel(snapshot(),64,64,255,0,0);
    // a custom RGBA geometry sees vec4 color; the existing RGB profile still sees vec3.
    attr(m,"type","shader");attr(m,"transparent","true");
    attr(m,"vertex","out vec4 tint;void main(){tint=color;gl_Position=projection_matrix*view_matrix*model_matrix*vec4(position,1);}");
    attr(m,"fragment","in vec4 tint;void main(){fragment_color=vec4(tint.rgb*tint.a,tint.a);}");pixel(snapshot(),64,64,128,0,0,128);
}

TEST_F(Scene3dTest, ImportedCamerasFrameTheSceneAndExplicitSelectionWins) {
    ASSERT_NE(load_page("test/scene3d/model-fidelity.ls"),nullptr);
    DomElement* scene=dom_find_element_by_id(page->root->as_element(),"fidelity-scene");ASSERT_NE(scene,nullptr);
    ImageSurface* image=scene3d_snapshot(scene,&ui,128,128,1);ASSERT_NE(image,nullptr)<<scene3d_diagnostic(scene);
    uint8_t finite[128*128*4];memcpy(finite,image->pixels,sizeof(finite));pixel(image,40,64,0,0,0);
    ASSERT_TRUE(scene->set_attribute("camera","fidelity-asset-camera-2"));mutated(scene);image=scene3d_snapshot(scene,&ui,128,128,1);ASSERT_NE(image,nullptr);
    EXPECT_NE(memcmp(finite,image->pixels,sizeof(finite)),0);unsigned at40=64*image->pitch+40*4;
    EXPECT_GT(((const uint8_t*)image->pixels)[at40]+((const uint8_t*)image->pixels)[at40+1]+((const uint8_t*)image->pixels)[at40+2],100u);
    ASSERT_TRUE(scene->set_attribute("camera","override"));mutated(scene);image=scene3d_snapshot(scene,&ui,128,128,1);ASSERT_NE(image,nullptr);
    unsigned at10=64*image->pitch+10*4;EXPECT_GT(((const uint8_t*)image->pixels)[at10]+((const uint8_t*)image->pixels)[at10+1]+((const uint8_t*)image->pixels)[at10+2],100u);
    DomElement* model=dom_find_element_by_id(page->root->as_element(),"fidelity-asset-node-0-primitive-0");ASSERT_NE(model,nullptr);
    ASSERT_TRUE(model->set_attribute("scale","10000 10000 1"));ASSERT_TRUE(scene->set_attribute("camera","fidelity-asset-camera-3"));mutated(scene);
    image=scene3d_snapshot(scene,&ui,128,128,1);ASSERT_NE(image,nullptr)<<scene3d_diagnostic(scene);
    unsigned center=64*image->pitch+64*4;EXPECT_GT(((const uint8_t*)image->pixels)[center]+((const uint8_t*)image->pixels)[center+1]+((const uint8_t*)image->pixels)[center+2],100u);
    Scene3dMatrix lens=scene3d_perspective(90,1,.1f,INFINITY);
    for(float v:lens.v) EXPECT_TRUE(isfinite(v));EXPECT_EQ(lens.v[10],-1);EXPECT_FLOAT_EQ(lens.v[14],-.2f);
}

TEST_F(Scene3dTest, GltfAndGlbRoundTripsKeepIndependentMapPixels) {
    Input* owner=InputManager::create_input(nullptr);MarkBuilder builder(owner);
    DomElement* ambient=element("light",root);attr(ambient,"type","ambient");DomElement* model=nullptr;
    for(const char* path:{"test/scene3d/assets/fidelity/model.gltf","test/scene3d/assets/fidelity/physical.gltf","test/scene3d/assets/fidelity/glass.gltf"}) {
    SCOPED_TRACE(path);if(model) root->remove_child(model);
    Input* source=input_from_url(builder.createString(path),builder.createString("scene3d-asset"),nullptr,doc.url);
    ASSERT_NE(source,nullptr);ASSERT_FALSE(source->parse_failed)<<source->parse_error_message;
    model=build_dom_tree_from_element(source->root.element,&doc,root);ASSERT_NE(model,nullptr);mutated();
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);uint8_t expected[128*128*4];memcpy(expected,image->pixels,sizeof(expected));
    unsigned center=64*image->pitch+64*4;
    EXPECT_GT(((const uint8_t*)image->pixels)[center]+((const uint8_t*)image->pixels)[center+1]+((const uint8_t*)image->pixels)[center+2],100u);
    for(bool binary:{false,true}) {
        StrBuf* bytes=strbuf_new();const char* error=nullptr;ASSERT_TRUE(format_gltf_bytes(source->root,binary,bytes,&error))<<error;
        Url* uri=url_parse_with_base(binary?"roundtrip.glb":"roundtrip.gltf",doc.url);
        Input* again=input_from_source_n(bytes->str,bytes->length,uri,builder.createString("scene3d-asset"),nullptr);strbuf_free(bytes);
        ASSERT_NE(again,nullptr);ASSERT_FALSE(again->parse_failed)<<again->parse_error_message;
        root->remove_child(model);model=build_dom_tree_from_element(again->root.element,&doc,root);ASSERT_NE(model,nullptr);mutated();
        image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected,image->pixels,sizeof(expected)),0);
    }
    }
}

TEST_F(Scene3dTest, PhysicalZeroFactorsRecoverStandardAndFactorTracksKeepTheirProgram) {
    attr(camera,"type","orthographic");attr(camera,"view_height","3");
    DomElement* object=mesh("box","#204060","standard"),*material=object->last_child->as_element();
    attr(object,"id","surface");attr(object,"rotation",".2 .35 0");attr(material,"roughness",".65");
    DomElement* sun=element("light",root);attr(sun,"type","directional");attr(sun,"position",".3 .2 2");attr(sun,"intensity",".3");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);uint8_t standard[128*128*4];memcpy(standard,image->pixels,sizeof(standard));
    attr(material,"type","physical");image=snapshot();ASSERT_NE(image,nullptr);
    EXPECT_EQ(memcmp(standard,image->pixels,sizeof(standard)),0);
    for (const char* mode:{"mask","blend"}) {
        attr(material,"alpha-mode",mode);attr(material,"opacity",".6");attr(material,"type","standard");
        image=snapshot();ASSERT_NE(image,nullptr);memcpy(standard,image->pixels,sizeof(standard));
        attr(material,"type","physical");image=snapshot();ASSERT_NE(image,nullptr);
        EXPECT_EQ(memcmp(standard,image->pixels,sizeof(standard)),0)<<mode;
    }
    attr(material,"alpha-mode","opaque");attr(material,"opacity","1");image=snapshot();ASSERT_NE(image,nullptr);memcpy(standard,image->pixels,sizeof(standard));
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));
    attr(material,"clearcoat","1");attr(material,"clearcoat-roughness",".15");image=snapshot();ASSERT_NE(image,nullptr);
    EXPECT_NE(memcmp(standard,image->pixels,sizeof(standard)),0);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.material_links,after.material_links);
    DomElement* clip=element("animation-clip",root);attr(clip,"id","coat");
    DomElement* track=element("keyframe-track",clip);attr(track,"path","surface.material.clearcoat");attr(track,"type","number");attr(track,"times","0 1");attr(track,"values","0 1");
    ASSERT_NE(snapshot(),nullptr);Scene3dAnimationState* state=scene3d_animations(root);ASSERT_NE(state,nullptr);
    AnimationActionState* action=scene3d_animation_action(state,"coat");ASSERT_NE(action,nullptr);ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(scene3d_animation_seek(state,.5));ASSERT_TRUE(scene3d_stats(root,&before));image=snapshot();ASSERT_NE(image,nullptr);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.material_links,after.material_links);EXPECT_EQ(before.projection_generation,after.projection_generation);
    AnimationValue value={};ASSERT_TRUE(scene3d_animation_value(state,material,"clearcoat",&value));EXPECT_NEAR(value.numbers[0],.5,1e-6);
    scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);
}

TEST_F(Scene3dTest, PhysicalMapsFourShadowsAndSkinPaletteFitTheCheckedBindingPlan) {
    attr(camera,"type","orthographic");attr(camera,"view_height","3");
    DomElement* object=buffer_quad("physical"),*g=object->first_child->as_element(),*m=object->last_child->as_element();
    attr(g,"uvs","0 0 1 0 1 1 0 1");attr(g,"uvs1","0 1 1 1 1 0 0 0");
    attr(g,"skin-indices","0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0");attr(g,"skin-weights","1 0 0 0 1 0 0 0 1 0 0 0 1 0 0 0");
    DomElement* rig=element("skeleton",root);attr(rig,"id","rig");DomElement* bone=element("bone",rig);attr(bone,"id","bone");attr(object,"skeleton","rig");
    const char* keys[]={"texture","metal-rough-texture","normal-texture","occlusion-texture","emissive-texture",
        "clearcoat-texture","clearcoat-roughness-texture","clearcoat-normal-texture","sheen-color-texture","sheen-roughness-texture"};
    for(unsigned i=0;i<10;i++) {
        char id[24];snprintf(id,sizeof(id),"layer-%u",i);
        DomElement* texture=map_texture(id,(i==2||i==7)?"test/scene3d/assets/fidelity/normal.png":"test/scene3d/assets/fidelity/colors.png");
        attr(texture,"uv-set",i%2?"1":"0");attr(m,keys[i],id);
    }
    attr(m,"clearcoat",".7");attr(m,"sheen",".4");attr(m,"sheen-color","#cc3366");attr(m,"emissive","#333333");
    DomElement* env=element("environment",root);attr(env,"id","studio");attr(env,"src","test/scene3d/assets/hdr/studio.hdr");attr(root,"environment","studio");
    for(unsigned i=0;i<4;i++) {
        DomElement* sun=element("light",root);attr(sun,"type","directional");attr(sun,"position",i%2?"1 1 4":"-1 1 4");
        attr(sun,"intensity",".2");attr(sun,"cast-shadow","true");attr(sun,"shadow-map-size","512");
    }
    ASSERT_NE(snapshot(),nullptr);Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));
    EXPECT_EQ(before.textures,10u);EXPECT_EQ(before.shadow_passes,4u);
    attr(m,"clearcoat",".4");attr(m,"sheen",".6");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(before.material_links,after.material_links);EXPECT_EQ(before.environment_builds,after.environment_builds);
    EXPECT_EQ(before.graphics.resources,after.graphics.resources);EXPECT_EQ(before.graphics.gpu_bytes,after.graphics.gpu_bytes);
    // only map presence changes the shader variant; returning to a prior mask reuses it.
    ASSERT_TRUE(m->remove_attribute("sheen-roughness-texture"));mutated();ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(after.material_links,before.material_links+1);
    attr(m,"sheen-roughness-texture","layer-9");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(after.material_links,before.material_links+1);
    for(unsigned i=0;i<100;i++) ASSERT_NE(snapshot(i%2?128:96,i%2?128:96),nullptr);
    Scene3dStats settled;ASSERT_TRUE(scene3d_stats(root,&settled));EXPECT_EQ(after.graphics.resources,settled.graphics.resources);
    EXPECT_EQ(after.graphics.gpu_bytes,settled.graphics.gpu_bytes);EXPECT_EQ(after.material_links,settled.material_links);
    scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);
    attr(m,"clearcoat-texture","missing");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"texture reference"),nullptr);
}

TEST_F(Scene3dTest, TransmissionZeroRecoversPhysicalAndOneCapturePreservesOpaqueColorAndDepth) {
    DomElement* m=glass_stage(),*glass=m->parent->as_element();
    attr(glass,"visible","false");ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);
    uint8_t background[128*128*4],opaque[128*128*4],refracted[128*128*4];memcpy(background,image->pixels,sizeof(background));
    attr(glass,"visible","true");image=snapshot();ASSERT_NE(image,nullptr);memcpy(opaque,image->pixels,sizeof(opaque));
    attr(m,"transmission","0");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(opaque,image->pixels,sizeof(opaque)),0);
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_EQ(before.transmission_captures,0u);
    attr(m,"ior","1");attr(m,"transmission","1");image=snapshot();ASSERT_NE(image,nullptr);
    const uint8_t* source=background+(48*128+80)*4;EXPECT_GT(source[0]+source[1]+source[2],100);
    pixel(image,80,48,source[0],source[1],source[2],255,2);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(after.transmission_captures,before.transmission_captures+1);
    EXPECT_EQ(after.graphics.frames,before.graphics.frames+1);EXPECT_EQ(after.material_links,before.material_links);
    EXPECT_EQ(after.graphics.resources,before.graphics.resources);
    ImageSurface* dense=snapshot(128,128,2);ASSERT_NE(dense,nullptr);pixel(dense,160,96,source[0],source[1],source[2],255,2);
    image=snapshot();ASSERT_NE(image,nullptr);
    memcpy(refracted,image->pixels,sizeof(refracted));attr(m,"ior","1.8");image=snapshot();ASSERT_NE(image,nullptr);
    EXPECT_NE(memcmp(refracted,image->pixels,sizeof(refracted)),0);
    memcpy(refracted,image->pixels,sizeof(refracted));attr(m,"thickness","2");image=snapshot();ASSERT_NE(image,nullptr);
    EXPECT_NE(memcmp(refracted,image->pixels,sizeof(refracted)),0);
    attr(m,"ior","1");attr(m,"thickness","1");attr(m,"attenuation-color","#00ff00");attr(m,"attenuation-distance","1");
    image=snapshot();ASSERT_NE(image,nullptr);pixel(image,80,48,0,source[1],0,255,2);
    ASSERT_TRUE(scene3d_stats(root,&before));ASSERT_EQ(snapshot(),image);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(before.graphics.frames,after.graphics.frames);EXPECT_EQ(before.transmission_captures,after.transmission_captures);
    attr(m,"alpha-mode","mask");attr(m,"opacity",".5");attr(m,"alpha-cutoff",".6");image=snapshot();ASSERT_NE(image,nullptr);
    EXPECT_EQ(memcmp(background,image->pixels,sizeof(background)),0);
    attr(m,"alpha-mode","opaque");attr(m,"opacity","1");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&before));
    attr(camera,"position",".25 0 4");attr(camera,"target",".25 0 0");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(before.projection_generation,after.projection_generation);EXPECT_EQ(after.transmission_captures,before.transmission_captures+1);
}

TEST_F(Scene3dTest, TransmissionMapsOverlapEmptyEdgesResizeAndRecoveryRetainTheSharedCapture) {
    DomElement* background,*m=glass_stage(&background),*glass=m->parent->as_element();attr(m,"transmission","1");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);uint8_t plain[128*128*4];memcpy(plain,image->pixels,sizeof(plain));
    DomElement* map=map_texture("glass-map","test/scene3d/assets/fidelity/layers.png");attr(map,"uv-set","1");attr(map,"uv-transform","0 -1 1 1 0 0");
    attr(m,"transmission-texture","glass-map");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_NE(memcmp(plain,image->pixels,sizeof(plain)),0);
    memcpy(plain,image->pixels,sizeof(plain));attr(m,"thickness-texture","glass-map");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_NE(memcmp(plain,image->pixels,sizeof(plain)),0);
    DomElement* second=mesh("box","#ffffff","physical"),*layer=second->last_child->as_element();attr(second,"position",".7 0 .4");attr(second,"scale",".3 .3 .3");attr(layer,"transmission",".8");
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(after.transmission_captures,before.transmission_captures+1);
    for(unsigned i=0;i<100;i++) ASSERT_NE(snapshot(i%2?128:96,i%2?128:96),nullptr);
    ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_EQ(after.graphics.resources,before.graphics.resources);EXPECT_EQ(after.graphics.gpu_bytes,before.graphics.gpu_bytes);
    scene3d_context_lost(root);image=snapshot();ASSERT_NE(image,nullptr);memcpy(plain,image->pixels,sizeof(plain));
    attr(camera,"fov","91");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(plain,image->pixels,sizeof(plain)),0);
    DomElement* post=element("postprocessing",root),*bloom=element("effect",post),*fxaa=element("effect",post);
    attr(bloom,"type","bloom");attr(bloom,"strength",".1");attr(bloom,"threshold",".5");attr(fxaa,"type","fxaa");
    ASSERT_TRUE(scene3d_stats(root,&before));ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(after.transmission_captures,before.transmission_captures+1);EXPECT_EQ(after.graphics.frames,before.graphics.frames+1);
    EXPECT_EQ(after.postprocess_passes,before.postprocess_passes+5);
    root->remove_child(post);mutated();image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(plain,image->pixels,sizeof(plain)),0);
    attr(background,"visible","false");attr(glass,"position","1.4 0 .5");ASSERT_NE(snapshot(),nullptr);
    // Blended transmission is supported; changing its coverage must change the rendered image.
    attr(background,"visible","true");attr(glass,"position","0 0 .5");
    attr(m,"alpha-mode","blend");attr(m,"opacity","0");image=snapshot();ASSERT_NE(image,nullptr);
    memcpy(plain,image->pixels,sizeof(plain));attr(m,"opacity",".5");image=snapshot();ASSERT_NE(image,nullptr);
    EXPECT_NE(memcmp(plain,image->pixels,sizeof(plain)),0);
    attr(m,"alpha-mode","opaque");attr(m,"attenuation-distance","0");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"attenuation-distance"),nullptr);
    attr(m,"attenuation-distance","1");ASSERT_NE(snapshot(),nullptr);
}

TEST_F(Scene3dTest, TransmissionTracksReserveTheirProgramAndRejectInvalidAbsorption) {
    DomElement* m=glass_stage();attr(m,"id","glass");
    DomElement* clip=element("animation-clip",root);attr(clip,"id","reveal");
    DomElement* factor=element("keyframe-track",clip);attr(factor,"path","glass.transmission");attr(factor,"type","number");attr(factor,"times","0 1");attr(factor,"values","0 1");
    DomElement* color=element("keyframe-track",clip);attr(color,"path","glass.attenuation-color");attr(color,"type","color");attr(color,"times","0 1");attr(color,"values","1 1 1 -1 1 1");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);uint8_t opaque[128*128*4];memcpy(opaque,image->pixels,sizeof(opaque));
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));
    Scene3dAnimationState* state=scene3d_animations(root);ASSERT_NE(state,nullptr);auto* action=scene3d_animation_action(state,"reveal");ASSERT_NE(action,nullptr);action->loop=ANIMATION_LOOP_ONCE;action->clamp=true;ASSERT_TRUE(animation_action_play(action));
    ASSERT_TRUE(scene3d_animation_seek(state,.25));image=snapshot();ASSERT_NE(image,nullptr);EXPECT_NE(memcmp(opaque,image->pixels,sizeof(opaque)),0);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.material_links,after.material_links);EXPECT_EQ(before.projection_generation,after.projection_generation);
    EXPECT_EQ(before.graphics.resources,after.graphics.resources);EXPECT_EQ(after.transmission_captures,before.transmission_captures+1);
    ASSERT_TRUE(scene3d_animation_seek(state,1));EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"attenuation-color"),nullptr);
    ASSERT_TRUE(scene3d_animation_seek(state,0));image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(opaque,image->pixels,sizeof(opaque)),0);
}

TEST_F(Scene3dTest, PointsKeepLogicalSizesColorsAndVertexSizesAcrossCamerasAndDensity) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* cloud=drawable("points","-1 0 0 0 0 0 1 0 0","#ffffff"),*g=cloud->first_child->as_element();
    attr(cloud,"size","16");attr(g,"point-sizes",".5 1 1.5");attr(g,"colors","1 0 0 0 1 0 0 0 1");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);pixel(image,32,64,255,0,0);pixel(image,64,64,0,255,0);pixel(image,96,64,0,0,255);
    EXPECT_EQ(color_span(image,0,64),8u);EXPECT_EQ(color_span(image,1,64),16u);EXPECT_EQ(color_span(image,2,64),24u);pixel(image,35,67,0,0,0,0);
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));
    attr(camera,"position","0 0 8");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,0,64),8u);
    attr(camera,"type","perspective");attr(camera,"fov","60");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_NEAR(color_span(image,0,64),8,1);
    image=snapshot(128,128,2);ASSERT_NE(image,nullptr);EXPECT_NEAR(color_span(image,0,128),16,1);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.projection_generation,after.projection_generation);EXPECT_EQ(before.material_links,after.material_links);
    EXPECT_EQ(before.geometries,after.geometries);EXPECT_EQ(after.graphics.draws-before.graphics.draws,6u);
    uint64_t frames=after.graphics.frames;ASSERT_EQ(snapshot(128,128,2),image);ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(after.graphics.frames,frames);
    scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);
    attr(cloud,"size","1");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_GT(color_span(image,1,64),0u);
}

TEST_F(Scene3dTest, SourceUvsDoNotChangePointCoverageAndLineCoordinatesInterpolate) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* cloud=drawable("points","0 0 0","#ffffff"),*g=cloud->first_child->as_element(),*m=cloud->last_child->as_element();
    attr(cloud,"size","24");attr(g,"drawable-uvs","source");attr(g,"uvs",".25 .75");
    DomElement* texture=map_texture("map","test/scene3d/assets/fidelity/colors.png");attr(texture,"uv-set","0");attr(m,"texture","map");attr(m,"alpha-mode","opaque");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,3,64),24u);pixel(image,64,64,255,0,0);
    pixel(image,54,54,0,0,0,0);pixel(image,64,55,255,0,0);
    root->remove_child(cloud);mutated();
    DomElement* path=drawable("line-segments","-1 0 0 1 0 0","#ffffff");g=path->first_child->as_element();m=path->last_child->as_element();
    attr(path,"width","12");attr(g,"drawable-uvs","source");attr(g,"uvs",".25 .75 .75 .75");attr(m,"texture","map");attr(m,"alpha-mode","opaque");
    image=snapshot();ASSERT_NE(image,nullptr);pixel(image,40,64,255,0,0);pixel(image,88,64,0,255,0);
    pixel(image,40,60,255,0,0);pixel(image,40,67,255,0,0);
}

TEST_F(Scene3dTest, SpritesFaceBothCamerasKeepAnchorsAndSampleGeneratedCoordinates) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* marker=drawable("sprite","0 0 0","#ffffff"),*m=marker->last_child->as_element();
    attr(marker,"size-mode","screen");attr(marker,"size","24 16");attr(marker,"center","0 0");
    DomElement* texture=map_texture("marker","test/scene3d/assets/fidelity/colors.png");attr(texture,"uv-set","0");attr(m,"texture","marker");attr(m,"alpha-mode","opaque");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,3,56),24u);EXPECT_EQ(color_span(image,3,76,true),16u);
    pixel(image,63,56,0,0,0,0);pixel(image,76,64,0,0,0,0);
    uint8_t front[128*128*4];memcpy(front,image->pixels,sizeof(front));Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));
    attr(camera,"position","4 0 4");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(front,image->pixels,sizeof(front)),0);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.projection_generation,after.projection_generation);EXPECT_EQ(before.graphics.gpu_bytes,after.graphics.gpu_bytes);
    attr(marker,"size-mode","world");attr(marker,"size","1 1");attr(marker,"center",".5 .5");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,3,64),32u);
    attr(camera,"position","0 0 4");attr(camera,"type","perspective");attr(camera,"fov","90");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,3,64),16u);
    attr(camera,"position","0 0 8");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,3,64),8u);
    attr(marker,"size-mode","screen");attr(marker,"size","24 16");image=snapshot(128,128,2);ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,3,128),48u);
    EXPECT_EQ(color_span(image,3,128,true),32u);
}

TEST_F(Scene3dTest, WideLinesKeepWidthClipBeforeExpansionAndInterpolateEndpointColors) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* path=drawable("line","-1 0 0 0 0 0 1 1 0"),*g=path->first_child->as_element(),*m=path->last_child->as_element();attr(path,"width","8");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,3,40,true),8u);pixel(image,40,59,0,0,0,0);
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));
    attr(camera,"type","perspective");attr(camera,"fov","60");attr(camera,"position","0 0 8");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,3,55,true),8u);
    image=snapshot(128,128,2);ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,3,110,true),16u);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.projection_generation,after.projection_generation);EXPECT_EQ(before.material_links,after.material_links);
    attr(camera,"position","0 0 0");attr(camera,"target","0 0 -1");attr(camera,"near","1");attr(camera,"far","10");attr(camera,"fov","90");
    attr(g,"positions","-.2 0 -.5 1 0 -3");attr(g,"colors","1 0 0 0 0 1");attr(m,"color","#ffffff");
    image=snapshot();ASSERT_NE(image,nullptr);pixel(image,63,64,0,0,0,0);
    float ndc=(68.5f-64)/64,t=(.2f+.5f*ndc)/(1.2f-2.5f*ndc);
    pixel(image,68,64,srgb_byte(1-t),0,srgb_byte(t),255,3);
    attr(g,"positions","0 0 -2 0 0 -2 0 0 -3");attr(g,"colors","");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(color_span(image,3,64),0u);
    attr(path,"width","0");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"positive"),nullptr);
}

TEST_F(Scene3dTest, MirroredPointInstancesStayInOneBatchAndSharedSourcesKeepTheirTopology) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* cloud=drawable("points","0 0 0"),*g=cloud->first_child->as_element();attr(cloud,"size","12");
    attr(cloud,"instances","1 0 0 0 0 1 0 0 0 0 1 0 -1 0 0 1 -1 0 0 0 0 1 0 0 0 0 1 0 1 0 0 1");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);pixel(image,32,64,255,0,0);pixel(image,96,64,255,0,0);
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_EQ(before.meshes,1u);EXPECT_EQ(before.graphics.draws,2u);
    for(unsigned i=0;i<100;i++) ASSERT_NE(snapshot(i%2?128:96,i%2?128:96),nullptr);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.graphics.resources,after.graphics.resources);EXPECT_EQ(before.graphics.gpu_bytes,after.graphics.gpu_bytes);
    ASSERT_TRUE(cloud->remove_attribute("instances"));attr(g,"id","shared");attr(g,"positions","-.6 -.5 0 .6 -.5 0 0 .5 0");mutated();
    DomElement* triangle=element("mesh",root);attr(triangle,"geometry","shared");DomElement* material=element("material",triangle);attr(material,"type","basic");attr(material,"color","#0000ff");
    DomElement* unused=element("geometry",root);attr(unused,"type","buffer");attr(unused,"positions","0 0 0");
    ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(after.geometries,2u);
    scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);
}

TEST_F(Scene3dTest, ImportedFaceFreePointAndLinePrimitivesRenderAndRetireTheirUploads) {
    Input* owner=InputManager::create_input(nullptr);MarkBuilder builder(owner);
    Input* source=input_from_url(builder.createString("test/scene3d/assets/fidelity/drawables.gltf"),builder.createString("scene3d-asset"),nullptr,doc.url);
    ASSERT_NE(source,nullptr);ASSERT_FALSE(source->parse_failed)<<source->parse_error_message;
    DomElement* model=build_dom_tree_from_element(source->root.element,&doc,root);ASSERT_NE(model,nullptr);mutated();
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);unsigned covered=0;
    for(unsigned y=0;y<image->height;y++) for(unsigned x=0;x<image->width;x++) covered+=((uint8_t*)image->pixels)[y*image->pitch+x*4+3]>0;
    EXPECT_GT(covered,80u);Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_EQ(before.geometries,3u);
    scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.graphics.gpu_bytes,after.graphics.gpu_bytes);
    root->remove_child(model);mutated();ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(after.geometries,0u);EXPECT_LT(after.graphics.gpu_bytes,before.graphics.gpu_bytes);
}

TEST(Scene3dMath, FrustumBoundsAndLodThresholdsAreConservativeAndStable) {
    auto lens=scene3d_perspective(90,1,1,10);
    EXPECT_TRUE(scene3d_clip_bounds(lens,{-1,-1,-3},{1,1,-2}));
    EXPECT_FALSE(scene3d_clip_bounds(lens,{5,0,-3},{6,1,-2}));
    EXPECT_FALSE(scene3d_clip_bounds(lens,{0,0,1},{1,1,2}));
    EXPECT_FALSE(scene3d_clip_bounds(lens,{0,0,-20},{1,1,-15}));
    EXPECT_TRUE(scene3d_clip_bounds(scene3d_perspective(90,1,1,INFINITY),{0,0,-1e10f},{1,1,-1e9f}));
    EXPECT_TRUE(scene3d_clip_bounds(lens,{NAN,0,0},{1,1,1}));
    EXPECT_TRUE(scene3d_clip_bounds(scene3d_orthographic(4,1,0,10),{2.125f,0,-2},{2.125f,0,-2},.125f,.125f));
    const float distances[]={0,10,30};
    EXPECT_EQ(scene3d_lod_level(distances,3,.1f,10.5,0,true),0u);
    EXPECT_EQ(scene3d_lod_level(distances,3,.1f,11.1,0,true),1u);
    EXPECT_EQ(scene3d_lod_level(distances,3,.1f,9.5,1,true),1u);
    EXPECT_EQ(scene3d_lod_level(distances,3,.1f,8.9,1,true),0u);
    EXPECT_EQ(scene3d_lod_level(distances,3,.1f,50,0,true),2u);
    EXPECT_EQ(scene3d_lod_level(distances,3,.1f,2,2,true),0u);
}

TEST_F(Scene3dTest, FrustumCullingPreservesPixelsDropsDrawsAndKeepsCameraResources) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    for(unsigned i=0;i<25;i++) {
        DomElement* object=mesh("plane","#ff0000",i==1?"standard":"basic");
        char position[40];snprintf(position,sizeof(position),"%u 0 0",i*4);attr(object,"position",position);
    }
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);pixel(image,64,64,255,0,0);
    uint8_t expected[128*128*4];memcpy(expected,image->pixels,sizeof(expected));Scene3dStats on,off,after;ASSERT_TRUE(scene3d_stats(root,&on));
    EXPECT_EQ(on.graphics.draws,2u);EXPECT_EQ(on.culled_draws,24u);EXPECT_EQ(on.material_links,2u);
    attr(root,"frustum-culling","false");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected,image->pixels,sizeof(expected)),0);
    ASSERT_TRUE(scene3d_stats(root,&off));EXPECT_EQ(off.graphics.draws-on.graphics.draws,26u);
    attr(root,"frustum-culling","true");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&on));
    attr(camera,"position","4 0 4");attr(camera,"target","4 0 0");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(on.material_links,after.material_links);EXPECT_EQ(on.projection_generation,after.projection_generation);
    attr(camera,"target","0 0 0");
    for(unsigned i=0;i<100;i++) {attr(camera,"position",i%2?"0 0 4":".1 0 4");ASSERT_NE(snapshot(),nullptr);}
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(on.graphics.gpu_bytes,after.graphics.gpu_bytes);EXPECT_EQ(on.graphics.resources,after.graphics.resources);
    EXPECT_EQ(on.material_links,after.material_links);EXPECT_EQ(on.projection_generation,after.projection_generation);
    scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);
}

TEST_F(Scene3dTest, FrustumBoundsIncludeWideEdgesAnchorsAndMirroredInstanceUnions) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* cloud=drawable("points","2.125 .5 0"),*line=drawable("line-segments","2.0625 -1 0 2.0625 0 0","#00ff00");
    attr(cloud,"size","16");attr(line,"width","8");
    DomElement* marker=drawable("sprite","-2.25 1 0","#0000ff");attr(marker,"size","1 .5");attr(marker,"center","0 .5");
    DomElement* batch=mesh();attr(batch,"instances","-1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1 1 0 0 0 0 1 0 0 0 0 1 0 10 0 0 1");
    for(float density:{1.f,2.f}) {
        ImageSurface* image=snapshot(128,128,density);ASSERT_NE(image,nullptr);pixel(image,(unsigned)(127*density),(unsigned)(48*density),255,0,0);
        unsigned bytes=(unsigned)image->pitch*(unsigned)image->height;lam::Temp<uint8_t> expected((uint8_t*)mem_alloc(bytes,MEM_CAT_RENDER));memcpy(expected.get(),image->pixels,bytes);
        attr(root,"frustum-culling","false");image=snapshot(128,128,density);ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected.get(),image->pixels,bytes),0);
        attr(root,"frustum-culling","true");
    }
    attr(root,"viewBox","0 0 256 128");ASSERT_NE(snapshot(),nullptr);
    attr(camera,"type","perspective");attr(camera,"infinite-far","true");ASSERT_NE(snapshot(),nullptr);
    attr(cloud,"frustum-culling","false");attr(cloud,"position","100 0 0");ASSERT_NE(snapshot(),nullptr);
}

TEST_F(Scene3dTest, WideMorphTargetsBlendAllWeightsAndRespondToEdits) {
    attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
    auto* object = drawable("mesh", "-1 -1 0 1 -1 0 0 1 0");
    auto* geometry = object->first_child->as_element();
    wide_render_morph(geometry, object, true);
    pixel(snapshot(),96,64,255,0,0); pixel(snapshot(),32,64,0,0,0,0);
    wide_render_weights(object, false);
    pixel(snapshot(),64,64,255,0,0); pixel(snapshot(),96,64,0,0,0,0);
    scene3d_context_lost(root);
    pixel(snapshot(),64,64,255,0,0);
}

TEST_F(Scene3dTest, WideMorphSharedGeometryKeepsIndependentConsumerWeights) {
    attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
    auto* resources = element("resources", root);
    auto* geometry = element("geometry", resources); attr(geometry, "id", "shared-wide");
    attr(geometry, "type", "buffer"); attr(geometry, "positions", "-.4 -.4 0 .4 -.4 0 0 .4 0");
    auto* first = element("mesh", root); attr(first, "geometry", "shared-wide"); attr(first, "position", "0 1 0");
    auto* red = element("material", first); attr(red, "type", "basic"); attr(red, "color", "#ff0000");
    auto* second = element("mesh", root); attr(second, "geometry", "shared-wide"); attr(second, "position", "0 -1 0");
    auto* green = element("material", second); attr(green, "type", "basic"); attr(green, "color", "#00ff00");
    wide_render_morph(geometry, first, false); wide_render_weights(second, true);
    auto* image = snapshot(); pixel(image,64,32,255,0,0); pixel(image,96,96,0,255,0); pixel(image,64,96,0,0,0,0);
    attr(camera, "position", "0 0 5");
    image = snapshot(); pixel(image,64,32,255,0,0); pixel(image,96,96,0,255,0); pixel(image,64,96,0,0,0,0);
}

TEST_F(Scene3dTest, WideMorphAnimationChangesTheRenderedPose) {
    attr(camera, "type", "orthographic"); attr(camera, "view_height", "4");
    auto* object = drawable("mesh", "-1 -1 0 1 -1 0 0 1 0"); attr(object, "id", "animated-face");
    wide_render_morph(object->first_child->as_element(), object, false);
    StrBuf* values = strbuf_new();
    for (unsigned key = 0; key < 2; key++) for (unsigned target = 0; target < 57; target++)
        strbuf_append_format(values, "%s%d", values->length ? " " : "", key == 1 && target == 56 ? 1 : 0);
    layer_track("wide-face", "animated-face.morph-weights", values->str); strbuf_free(values);
    auto* state = scene3d_prepare_animations(root); ASSERT_NE(state, nullptr);
    auto* action = scene3d_animation_action(state, "wide-face"); ASSERT_NE(action, nullptr);
    ASSERT_TRUE(animation_action_play(action)); ASSERT_TRUE(scene3d_animation_seek(state, .5));
    pixel(snapshot(),80,64,255,0,0); pixel(snapshot(),36,64,0,0,0,0);
    ASSERT_TRUE(scene3d_animation_seek(state, .75));
    pixel(snapshot(),88,64,255,0,0); pixel(snapshot(),40,64,0,0,0,0);
}

TEST_F(Scene3dTest, WideMorphWeightsUpdateShadowCasters) {
    auto* leaf = buffer_quad("standard");
    auto* leaf_material = leaf->last_child->as_element();
    attr(leaf_material, "color", "#00ff00"); attr(leaf_material, "side", "double");
    attr(leaf_material, "foliage", "1"); attr(leaf_material, "foliage-thickness", "0");
    auto* sun = element("light", root); attr(sun, "type", "directional");
    attr(sun, "position", "0 0 -3"); attr(sun, "cast-shadow", "true"); attr(sun, "shadow-map-size", "512");
    auto* caster = drawable("mesh", "-1 -1 0 1 -1 0 0 1 0"); attr(caster, "position", "0 0 -1");
    attr(caster->last_child->as_element(), "side", "double");
    wide_render_morph(caster->first_child->as_element(), caster, false);
    pixel(snapshot(),64,64,0,0,0);
    wide_render_weights(caster, true);
    ImageSurface* lit = snapshot(); ASSERT_NE(lit, nullptr);
    EXPECT_GT(((const uint8_t*)lit->pixels)[64*lit->pitch+64*4+1],200);
    wide_render_weights(caster, false);
    pixel(snapshot(),64,64,0,0,0);
}

TEST_F(Scene3dTest, DeformedAndShaderGeometryUsesAuthoredEnvelopesOrStaysUnculled) {
    doc.page_kind = DOM_PAGE_KIND_LAMBDA_SCRIPT;
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* object=drawable("mesh","-1 -1 0 1 -1 0 0 1 0"),*g=object->first_child->as_element(),*m=object->last_child->as_element();
    attr(object,"position","10 0 0");attr(object,"morph-weights","1");attr(g,"morph-positions","-10 0 0 -10 0 0 -10 0 0");
    pixel(snapshot(),64,64,255,0,0);Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_EQ(before.visibility_tests,0u);
    attr(object,"bounds","-11 -1 0 1 1 0");pixel(snapshot(),64,64,255,0,0);
    ASSERT_TRUE(g->remove_attribute("morph-positions"));ASSERT_TRUE(object->remove_attribute("morph-weights"));ASSERT_TRUE(object->remove_attribute("bounds"));mutated();
    attr(m,"type","shader");attr(m,"vertex","void main(){gl_Position=projection_matrix*view_matrix*model_matrix*vec4(position+vec3(-10,0,0),1);}");
    attr(m,"fragment","void main(){fragment_color=vec4(1,0,0,1);}");pixel(snapshot(),64,64,255,0,0);
    ASSERT_TRUE(scene3d_stats(root,&before));attr(camera,"position","30 0 4");attr(camera,"target","30 0 0");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.visibility_tests,after.visibility_tests);EXPECT_EQ(after.graphics.draws-before.graphics.draws,2u);
    attr(object,"bounds","-11 -1 0 -9 1 0");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&before));
    attr(camera,"position","31 0 4");attr(camera,"target","31 0 0");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(after.culled_draws-before.culled_draws,1u);EXPECT_EQ(after.graphics.draws-before.graphics.draws,1u);
    attr(object,"bounds","1 0 0 -1 1 1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"bounds"),nullptr);
}

TEST_F(Scene3dTest, OffCameraCastersKeepTheirShadowWhenPresentationIsCulled) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* receiver=mesh("plane","#ffffff","lambert");attr(receiver->first_child->as_element(),"size","4 4 1");
    DomElement* caster=mesh("box","#ffffff","lambert");attr(caster->first_child->as_element(),"size",".5 .5 .5");attr(caster,"position","3 0 1.5");
    DomElement* sun=element("light",root);attr(sun,"type","directional");attr(sun,"position","4 0 4");attr(sun,"cast-shadow","true");attr(sun,"shadow-size","256");attr(sun,"shadow-normal-bias","0");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);uint8_t shadowed[128*128*4];memcpy(shadowed,image->pixels,sizeof(shadowed));
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_GE(before.culled_draws,1u);
    attr(root,"frustum-culling","false");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(shadowed,image->pixels,sizeof(shadowed)),0);
    attr(root,"frustum-culling","true");attr(caster,"cast-shadow","false");image=snapshot();ASSERT_NE(image,nullptr);
    unsigned changed=0;for(unsigned i=0;i<sizeof(shadowed);i++) changed+=((uint8_t*)image->pixels)[i]!=shadowed[i];EXPECT_GT(changed,100u);
    ASSERT_TRUE(scene3d_stats(root,&before));attr(camera,"position",".1 0 4");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.shadow_passes,after.shadow_passes);
    // a distant presentation may choose an empty level; its highest-detail caster still shadows.
    attr(camera,"position","0 0 4");attr(caster,"cast-shadow","true");
    DomElement* lod=element("lod",root);attr(lod,"distances","0 1");DomElement* high=element("group",lod);element("group",lod);
    ASSERT_TRUE(root->remove_child(caster));ASSERT_TRUE(high->append_child(caster));mutated();
    image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(shadowed,image->pixels,sizeof(shadowed)),0);
    ASSERT_TRUE(root->remove_child(lod));mutated();ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(after.lod_state_bytes,0u);
}

TEST_F(Scene3dTest, LodSwitchesBothWaysWithHysteresisAndRetainsEveryLevel) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* lod=element("lod",root);attr(lod,"distances","0 10 30");
    const char* tags[]={"mesh","sprite","points"},*colors[]={"#ff0000","#00ff00","#0000ff"};
    for(unsigned level=0;level<3;level++) {
        DomElement* group=element("group",lod),*object=mesh(level?"buffer":"plane",colors[level],"basic",group,tags[level]);
        if(level) {attr(object->first_child->as_element(),"positions","0 0 0");attr(object,"size-mode","screen");attr(object,"size",level==1?"32 32":"24");}
    }
    pixel(snapshot(),64,64,255,0,0);Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_EQ(before.geometries,3u);EXPECT_EQ(before.lod_skips,2u);
    const char* positions[]={"0 0 10.5","0 0 11.1","0 0 10.1","0 0 9.5","0 0 8.9","0 0 40","0 0 28","0 0 26","0 0 4"};
    const unsigned levels[]={0,1,1,1,0,2,2,1,0};
    for(unsigned i=0;i<9;i++) {attr(camera,"position",positions[i]);pixel(snapshot(),64,64,levels[i]==0?255:0,levels[i]==1?255:0,levels[i]==2?255:0);}
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.projection_generation,after.projection_generation);EXPECT_EQ(before.material_links,after.material_links);
    EXPECT_EQ(before.graphics.gpu_bytes,after.graphics.gpu_bytes);EXPECT_EQ(after.graphics.draws-before.graphics.draws,18u);
    for(unsigned i=0;i<100;i++) {attr(camera,"position",i%2?"0 0 10.2":"0 0 9.8");pixel(snapshot(),64,64,255,0,0);}
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.material_links,after.material_links);EXPECT_EQ(before.graphics.resources,after.graphics.resources);
    scene3d_context_lost(root);pixel(snapshot(),64,64,255,0,0);
    attr(root,"frustum-culling","false");pixel(snapshot(),64,64,255,0,0);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.lod_state_bytes,after.lod_state_bytes);
    attr(lod,"distances","0 10 10");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"increase"),nullptr);
}

TEST_F(Scene3dTest, NestedLodKeepsInactiveAnimationAndRetiresItsSelectionState) {
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    DomElement* lod=element("lod",root);attr(lod,"distances","0 10");
    DomElement* near=element("group",lod);mesh("plane","#ff0000","basic",near);
    DomElement* far=element("group",lod);attr(far,"id","far-level");
    DomElement* nested=element("lod",far);attr(nested,"distances","0");DomElement* level=element("group",nested);
    DomElement* green=mesh("plane","#00ff00","basic",level);attr(green->first_child->as_element(),"size","1 1 1");
    DomElement* clip=element("animation-clip",root);attr(clip,"id","move-hidden");DomElement* track=element("keyframe-track",clip);
    attr(track,"path","far-level.position");attr(track,"type","vector");attr(track,"times","0 1");attr(track,"values","0 0 0 1 0 0");
    pixel(snapshot(),64,64,255,0,0);auto* state=scene3d_animations(root);auto* action=scene3d_animation_action(state,"move-hidden");ASSERT_NE(action,nullptr);
    action->loop=ANIMATION_LOOP_ONCE;action->clamp=true;ASSERT_TRUE(animation_action_play(action));ASSERT_TRUE(scene3d_animation_seek(state,1));pixel(snapshot(),64,64,255,0,0);
    Scene3dStats before,after;ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_EQ(before.lods,2u);
    attr(camera,"position","0 0 12");ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);pixel(image,96,64,0,255,0);pixel(image,64,64,0,0,0,0);
    ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(before.projection_generation,after.projection_generation);EXPECT_EQ(before.graphics.gpu_bytes,after.graphics.gpu_bytes);
    ASSERT_TRUE(root->remove_child(lod));mutated();
    // retire the disconnected binding before validating the reduced scene.
    ASSERT_TRUE(root->remove_child(clip));mutated();ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(after.lods,0u);EXPECT_EQ(after.lod_state_bytes,0u);
}

TEST_F(Scene3dTest, BufferAccountingCountsCpuCopiesOnlyWhenTheyAreRetained) {
    char diagnostic[256];auto* graphics=native_gl_create(true,diagnostic,sizeof(diagnostic));ASSERT_NE(graphics,nullptr)<<diagnostic;
    NativeGlStats base,upload,copied,retired;ASSERT_TRUE(native_gl_stats(graphics,&base));const float values[]={0,1,2,3};
    auto vertex=native_gl_buffer(graphics,values,sizeof(values),false);ASSERT_NE(vertex.id,0u);ASSERT_TRUE(native_gl_stats(graphics,&upload));
    EXPECT_EQ(upload.gpu_bytes-base.gpu_bytes,sizeof(values));EXPECT_EQ(upload.cpu_bytes,base.cpu_bytes);
    auto index=native_gl_buffer(graphics,values,sizeof(values),true);ASSERT_NE(index.id,0u);ASSERT_TRUE(native_gl_stats(graphics,&copied));
    EXPECT_EQ(copied.gpu_bytes-upload.gpu_bytes,sizeof(values));EXPECT_EQ(copied.cpu_bytes-upload.cpu_bytes,sizeof(values));
    native_gl_release(graphics,vertex);native_gl_release(graphics,index);ASSERT_TRUE(native_gl_stats(graphics,&retired));
    EXPECT_EQ(retired.gpu_bytes,base.gpu_bytes);EXPECT_EQ(retired.cpu_bytes,base.cpu_bytes);EXPECT_EQ(retired.resources,base.resources);native_gl_destroy(graphics);
}

TEST_F(Scene3dTest, OutdoorFogUsesLinearDistanceAndPreservesBackgroundAndAlpha) {
    attr(root,"background","#192733");DomElement* plane=mesh();
    DomElement* fog=element("fog",root);attr(fog,"type","linear");attr(fog,"color","#0000ff");attr(fog,"near","2");attr(fog,"far","6");
    pixel(snapshot(),64,64,188,0,188);pixel(snapshot(),0,0,25,39,51);
    DomElement* material=plane->last_child->as_element();attr(material,"opacity",".5");attr(root,"background","transparent");
    pixel(snapshot(),64,64,94,0,94,128,4);
    attr(fog,"far","1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"invalid fog"),nullptr);
    attr(fog,"far","6");ASSERT_NE(snapshot(),nullptr);
    DomElement* extra=element("fog",root);attr(extra,"type","linear");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"one leaf fog"),nullptr);
}

TEST_F(Scene3dTest, OutdoorFogCoversAllBuiltInMaterialsAndHeightDensity) {
    DomElement* plane=mesh(),*material=plane->last_child->as_element();
    DomElement* fog=element("fog",root);attr(fog,"type","exp2");attr(fog,"color","#0000ff");attr(fog,"density","10");
    for(const char* kind:{"basic","lambert","standard","physical"}) {
        attr(material,"type",kind);pixel(snapshot(),64,64,0,0,255);
    }
    attr(material,"type","basic");attr(material,"color","#ffffff");
    attr(camera,"type","orthographic");attr(camera,"view_height","4");
    attr(plane,"scale",".4 .4 1");attr(plane,"position","0 .7 0");
    DomElement* lower=mesh("plane","#ffffff");attr(lower,"scale",".4 .4 1");attr(lower,"position","0 -.7 0");
    attr(fog,"type","height");attr(fog,"color","#000000");attr(fog,"density",".3");attr(fog,"falloff","2");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);
    auto* high=(const uint8_t*)image->pixels+42*image->pitch+64*4;
    auto* low=(const uint8_t*)image->pixels+86*image->pitch+64*4;
    EXPECT_GT(high[0],low[0]+35);
    uint8_t expected[128*128*4];memcpy(expected,image->pixels,sizeof(expected));
    scene3d_context_lost(root);image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected,image->pixels,sizeof(expected)),0);
}

TEST_F(Scene3dTest, OutdoorFoliageBacklightHonorsOccludingShadows) {
    DomElement* leaf=buffer_quad("standard"),*material=leaf->last_child->as_element();
    attr(material,"color","#00ff00");attr(material,"side","double");
    DomElement* sun=element("light",root);attr(sun,"type","directional");attr(sun,"position","0 0 -3");attr(sun,"cast-shadow","true");attr(sun,"shadow-map-size","512");
    pixel(snapshot(),64,64,0,0,0);
    attr(material,"foliage","1");attr(material,"foliage-thickness","0");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);EXPECT_GT(((const uint8_t*)image->pixels)[64*image->pitch+64*4+1],200);
    DomElement* caster=mesh("box");attr(caster,"position","0 0 -1");attr(caster->first_child->as_element(),"size",".8 .8 .3");
    pixel(snapshot(),64,64,0,0,0);
    attr(caster,"cast-shadow","false");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_GT(((const uint8_t*)image->pixels)[64*image->pitch+64*4+1],200);
    attr(material,"foliage","1.1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
}

TEST_F(Scene3dTest, OutdoorWindSharesVisibleAndShadowDeformationAndRestoresExactly) {
    mesh("plane","#ff0000","lambert");
    DomElement* sun=element("light",root);attr(sun,"type","directional");attr(sun,"position","3 0 3");attr(sun,"cast-shadow","true");attr(sun,"shadow-map-size","512");
    DomElement* leaf=buffer_quad("standard"),*geometry=leaf->first_child->as_element(),*material=leaf->last_child->as_element();
    attr(geometry,"positions","-.2 0 0 .2 0 0 .2 1 0 -.2 1 0");attr(leaf,"position",".75 -.5 .75");
    attr(material,"color","#00ff00");attr(material,"side","double");attr(material,"wind-strength",".8");attr(material,"wind-height","1");attr(material,"wind-frequency","0");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);uint8_t expected[128*128*4];memcpy(expected,image->pixels,sizeof(expected));
    Scene3dStats initial={};ASSERT_TRUE(scene3d_stats(root,&initial));
    attr(material,"wind-phase","1.5707963");image=snapshot();ASSERT_NE(image,nullptr);
    unsigned changed=0;for(unsigned i=0;i<sizeof(expected);i+=4) if(memcmp(expected+i,(const uint8_t*)image->pixels+i,4)) changed++;
    EXPECT_GT(changed,50u);Scene3dStats moved={};ASSERT_TRUE(scene3d_stats(root,&moved));EXPECT_EQ(moved.shadow_passes,initial.shadow_passes+1);
    attr(material,"wind-phase","0");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected,image->pixels,sizeof(expected)),0);
    scene3d_context_lost(root);image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected,image->pixels,sizeof(expected)),0);
}

TEST_F(Scene3dTest, OutdoorCascadesShareSlotsRetainCameraResourcesAndRecover) {
    mesh("plane","#ff0000","lambert");
    DomElement* sun=element("light",root);attr(sun,"type","directional");attr(sun,"position","3 0 3");attr(sun,"cast-shadow","true");
    attr(sun,"shadow-cascades","3");attr(sun,"shadow-distance","10");attr(sun,"shadow-map-size","512");
    DomElement* caster=mesh("box","#00ff00","lambert");attr(caster->first_child->as_element(),"size",".3 .3 .3");attr(caster,"position",".75 0 .75");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);pixel(image,64,64,0,0,0);pixel(image,52,64,218,0,0);
    uint8_t expected[128*128*4];memcpy(expected,image->pixels,sizeof(expected));
    Scene3dStats before={};ASSERT_TRUE(scene3d_stats(root,&before));EXPECT_EQ(before.shadow_passes,3u);
    attr(camera,"fov","80");ASSERT_NE(snapshot(),nullptr);Scene3dStats after={};ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(after.projection_generation,before.projection_generation);EXPECT_EQ(after.graphics.gpu_bytes,before.graphics.gpu_bytes);EXPECT_GT(after.shadow_passes,before.shadow_passes);
    attr(camera,"fov","90");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected,image->pixels,sizeof(expected)),0);
    scene3d_context_lost(root);image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected,image->pixels,sizeof(expected)),0);
    DomElement* extra=element("light",root);attr(extra,"type","directional");attr(extra,"position","0 1 1");attr(extra,"cast-shadow","true");attr(extra,"shadow-cascades","2");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"shadow light quota"),nullptr);
    attr(extra,"cast-shadow","false");attr(sun,"type","point");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"directional shadow cascades"),nullptr);
}

TEST_F(Scene3dTest, OutdoorAnimatedWindRetainsGeometryWhileMovingItsShadow) {
    mesh("plane","#ff0000","lambert");
    DomElement* sun=element("light",root);attr(sun,"type","directional");attr(sun,"position","3 0 3");attr(sun,"cast-shadow","true");attr(sun,"shadow-map-size","512");
    DomElement* leaf=buffer_quad("standard"),*geometry=leaf->first_child->as_element(),*material=leaf->last_child->as_element();
    attr(geometry,"positions","-.2 0 0 .2 0 0 .2 1 0 -.2 1 0");attr(leaf,"position",".75 -.5 .75");attr(material,"id","leaf");
    attr(material,"color","#00ff00");attr(material,"side","double");attr(material,"wind-strength",".8");attr(material,"wind-frequency","0");
    DomElement* clip=element("animation-clip",root);attr(clip,"id","wind");
    DomElement* track=element("keyframe-track",clip);attr(track,"path","leaf.wind-phase");attr(track,"type","number");attr(track,"times","0 1");attr(track,"values","0 1.5707963");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);uint64_t original=hash_fnv1a_64(image->pixels,(size_t)image->pitch*image->height);
    Scene3dStats before={};ASSERT_TRUE(scene3d_stats(root,&before));auto* state=scene3d_animations(root);auto* action=scene3d_animation_action(state,"wind");ASSERT_NE(action,nullptr);
    ASSERT_TRUE(animation_action_play(action));ASSERT_TRUE(scene3d_animation_seek(state,.8));image=snapshot();ASSERT_NE(image,nullptr);
    EXPECT_NE(hash_fnv1a_64(image->pixels,(size_t)image->pitch*image->height),original);Scene3dStats after={};ASSERT_TRUE(scene3d_stats(root,&after));
    EXPECT_EQ(after.projection_generation,before.projection_generation);EXPECT_EQ(after.graphics.gpu_bytes,before.graphics.gpu_bytes);EXPECT_GT(after.shadow_passes,before.shadow_passes);
    ASSERT_TRUE(animation_action_stop(action));ASSERT_TRUE(scene3d_animation_update(state,0));image=snapshot();ASSERT_NE(image,nullptr);
    EXPECT_EQ(hash_fnv1a_64(image->pixels,(size_t)image->pitch*image->height),original);
}

TEST_F(Scene3dTest, OutdoorWaterRipplesRetainOpaqueCaptureAndRejectInvalidFactors) {
    DomElement* material=glass_stage();attr(material,"transmission","1");attr(material,"ior","1.333");
    attr(material,"water-amplitude",".15");attr(material,"water-frequency","4");attr(material,"water-phase","0");
    ImageSurface* image=snapshot();ASSERT_NE(image,nullptr);uint8_t expected[128*128*4];memcpy(expected,image->pixels,sizeof(expected));
    attr(material,"water-phase","1.2");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_NE(memcmp(expected,image->pixels,sizeof(expected)),0);
    attr(material,"water-phase","0");image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected,image->pixels,sizeof(expected)),0);
    Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(root,&stats));EXPECT_EQ(stats.simulation_steps,0u);EXPECT_EQ(stats.transmission_captures,3u);
    scene3d_context_lost(root);image=snapshot();ASSERT_NE(image,nullptr);EXPECT_EQ(memcmp(expected,image->pixels,sizeof(expected)),0);
    attr(material,"water-amplitude","-1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
}

TEST_F(Scene3dTest, SurfaceEditsKeepSleepingBodiesAndRejectInvalidGeometryAtomically) {
    auto* config=element("physics",root);attr(config,"gravity","0 0 0");attr(config,"timestep",".01");
    auto* fixed=element("rigid-body",root);attr(fixed,"id","ground");attr(fixed,"type","fixed");
    auto* surface=element("collider",fixed);attr(surface,"id","ground-shape");attr(surface,"shape","mesh");
    attr(surface,"vertices","-2 0 -2 2 0 -2 -2 0 2 2 0 2");attr(surface,"indices","0 2 1 1 2 3");
    auto* body=element("rigid-body",root);attr(body,"id","ball");attr(body,"type","dynamic");attr(body,"position","0 2 0");
    auto* collider=element("collider",body);attr(collider,"id","ball-shape");attr(collider,"shape","sphere");mesh("box","#ff0000","basic",body);
    ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);auto* runtime=scene3d_runtime(root);PhysicsState result={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(physics,100,&result,&error));ASSERT_TRUE(result.bodies[1].sleeping);
    attr(camera,"fov","60");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_physics_advance(physics,0,&result,&error));
    EXPECT_TRUE(result.bodies[1].sleeping);EXPECT_EQ(result.tick,100u);
    attr(surface,"indices","0 2 99");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_EQ(scene3d_physics(root),physics);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&result,&error));EXPECT_EQ(result.tick,100u);EXPECT_TRUE(result.bodies[1].sleeping);
    attr(surface,"indices","0 2 1 1 2 3");attr(surface,"vertices","-2 1 -2 2 1 -2 -2 1 2 2 1 2");ASSERT_NE(snapshot(),nullptr);
    EXPECT_EQ(scene3d_physics(root),physics);EXPECT_EQ(scene3d_runtime(root),runtime);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&result,&error));EXPECT_EQ(result.tick,100u);EXPECT_DOUBLE_EQ(result.bodies[1].pose.position.y,2);
    auto* grid_body=element("rigid-body",root);attr(grid_body,"id","grid");attr(grid_body,"type","fixed");
    auto* grid=element("collider",grid_body);attr(grid,"id","grid-shape");attr(grid,"shape","heightfield");
    attr(grid,"rows","2");attr(grid,"columns","2");attr(grid,"heights","0 0 0 1");attr(grid,"cell-size","1 1");ASSERT_NE(snapshot(),nullptr);
    // adding an owner rebuilds; subsequent height-only edits retain that world's tick and runtime.
    physics=scene3d_physics(root);runtime=scene3d_runtime(root);ASSERT_TRUE(scene3d_physics_advance(physics,10,&result,&error));
    attr(grid,"heights","0 0 0 2");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics(root),physics);EXPECT_EQ(scene3d_runtime(root),runtime);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&result,&error));EXPECT_EQ(result.tick,10u);
}

TEST_F(Scene3dTest, ReferencedHullEditsRetainSharedWorldMotionAndRejectBadResources) {
    auto* config=element("physics",root);attr(config,"gravity","0 0 0");attr(config,"timestep",".01");
    DomElement* bodies[2];DomElement* colliders[2];
    for(unsigned i=0;i<2;i++) {
        bodies[i]=element("rigid-body",root);attr(bodies[i],"id",i?"right":"left");attr(bodies[i],"type","dynamic");
        attr(bodies[i],"position",i?"2 0 0":"-2 0 0");
        colliders[i]=element("collider",bodies[i]);attr(colliders[i],"id",i?"right-shape":"left-shape");
        attr(colliders[i],"shape","convex");attr(colliders[i],"geometry","shared-hull");mesh("box","#ff9933","basic",bodies[i]);
    }
    // definitions follow the bodies; one shared authoring edit must reach both owned colliders.
    auto* resources=element("resources",root);auto* hull=element("collision-geometry",resources);
    attr(hull,"id","shared-hull");attr(hull,"version","1");attr(hull,"shape","convex");
    const char* cube="-.5 -.5 -.5 .5 -.5 -.5 -.5 .5 -.5 .5 .5 -.5 -.5 -.5 .5 .5 -.5 .5 -.5 .5 .5 .5 .5 .5";
    attr(hull,"vertices",cube);ASSERT_NE(snapshot(),nullptr);
    auto* physics=scene3d_physics(root);auto* runtime=scene3d_runtime(root);PhysicsState state={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(physics,100,&state,&error));ASSERT_EQ(state.body_count,2u);
    for(size_t i=0;i<2;i++){EXPECT_TRUE(state.bodies[i].sleeping);EXPECT_NEAR(state.bodies[i].mass,1,1e-12);}
    attr(camera,"fov","60");attr(hull,"vertices",cube);ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,100u);
    for(size_t i=0;i<2;i++)EXPECT_TRUE(state.bodies[i].sleeping);
    attr(hull,"version","2");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"version 1"),nullptr);EXPECT_EQ(scene3d_physics(root),physics);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,100u);
    for(size_t i=0;i<2;i++){EXPECT_TRUE(state.bodies[i].sleeping);EXPECT_NEAR(state.bodies[i].mass,1,1e-12);}
    attr(hull,"version","1");attr(colliders[0],"geometry","missing");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    attr(colliders[0],"geometry","shared-hull");attr(hull,"vertices","0 0 0 1 0 0 0 1 0 1 1 0");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_EQ(scene3d_physics(root),physics);
    attr(hull,"vertices","-1 -1 -1 1 -1 -1 -1 1 -1 1 1 -1 -1 -1 1 1 -1 1 -1 1 1 1 1 1");
    attr(bodies[0],"linear-velocity","1 0 0");ASSERT_NE(snapshot(),nullptr);
    EXPECT_EQ(scene3d_physics(root),physics);EXPECT_EQ(scene3d_runtime(root),runtime);
    ASSERT_TRUE(scene3d_physics_advance(physics,10,&state,&error));EXPECT_EQ(state.tick,110u);
    for(size_t i=0;i<2;i++)EXPECT_NEAR(state.bodies[i].mass,8,1e-12);
    EXPECT_NEAR(state.bodies[0].pose.position.x,-1.9,1e-12);EXPECT_DOUBLE_EQ(state.bodies[0].velocity.x,1);
    EXPECT_DOUBLE_EQ(state.bodies[1].pose.position.x,2);
}

TEST_F(Scene3dTest, CollisionResourceInstancesKeepTheExistingWorldStorageQuota) {
    element("physics",root);auto* resources=element("resources",root);auto* grid=element("collision-geometry",resources);
    attr(grid,"id","grid-data");attr(grid,"version","1");attr(grid,"shape","heightfield");
    attr(grid,"rows","2");attr(grid,"columns","2");attr(grid,"heights","0 0 0 0");
    const char* owners[]={"one","two","three"};const char* shapes[]={"shape-one","shape-two","shape-three"};
    for(unsigned i=0;i<3;i++) {
        auto* body=element("rigid-body",root);attr(body,"id",owners[i]);attr(body,"type","fixed");
        auto* collider=element("collider",body);attr(collider,"id",shapes[i]);attr(collider,"shape","heightfield");attr(collider,"geometry","grid-data");
    }
    ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);PhysicsState state={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(physics,3,&state,&error));
    StrBuf* heights=strbuf_new();ASSERT_NE(heights,nullptr);
    for(unsigned i=0;i<PHYSICS_WORLD_MAX_VERTICES/2;i++)strbuf_append_str(heights,"0 ");
    attr(grid,"rows","128");attr(grid,"columns","256");attr(grid,"heights",heights->str);strbuf_free(heights);
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_EQ(scene3d_physics(root),physics);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,3u);
    attr(grid,"rows","2");attr(grid,"columns","2");attr(grid,"heights","0 0 0 0");ASSERT_NE(snapshot(),nullptr);
    EXPECT_EQ(scene3d_physics(root),physics);ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,3u);
}

TEST_F(Scene3dTest, JointEditsRetainMotionAndRejectInvalidFramesWithoutReplacingTheWorld) {
    auto* config=element("physics",root);attr(config,"gravity","0 -10 0");attr(config,"timestep",".01");
    auto* joint=element("joint",root);attr(joint,"id","hinge");attr(joint,"type","hinge");attr(joint,"body-a","anchor");attr(joint,"body-b","bob");
    attr(joint,"anchor-b","0 1 0");attr(joint,"limits","true");attr(joint,"lower-limit","-.3");attr(joint,"upper-limit",".3");
    attr(joint,"motor","true");attr(joint,"motor-speed","1");attr(joint,"motor-max-force","1");
    auto* anchor=element("rigid-body",root);attr(anchor,"id","anchor");attr(anchor,"type","fixed");attr(anchor,"position","0 1.5 0");
    auto* bob=element("rigid-body",root);attr(bob,"id","bob");attr(bob,"type","dynamic");attr(bob,"position","0 .5 0");
    auto* shape=element("collider",bob);attr(shape,"id","shape");attr(shape,"shape","sphere");attr(shape,"radius",".2");mesh("box","#ff9933","basic",bob);
    ASSERT_NE(snapshot(),nullptr);auto* world=scene3d_physics(root);auto* runtime=scene3d_runtime(root);PhysicsState state={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(world,80,&state,&error));ASSERT_EQ(state.joint_count,1u);EXPECT_NEAR(state.joints[0].coordinate,.3,.005);
    attr(joint,"motor-speed","-1");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics(root),world);EXPECT_EQ(scene3d_runtime(root),runtime);
    ASSERT_TRUE(scene3d_physics_advance(world,80,&state,&error));EXPECT_EQ(state.tick,160u);EXPECT_NEAR(state.joints[0].coordinate,-.3,.005);
    double angle=state.joints[0].coordinate;attr(joint,"lower-limit","1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root),"joint"),nullptr);EXPECT_EQ(scene3d_physics(root),world);
    ASSERT_TRUE(scene3d_physics_advance(world,0,&state,&error));EXPECT_EQ(state.tick,160u);EXPECT_DOUBLE_EQ(state.joints[0].coordinate,angle);
    attr(joint,"lower-limit","-.3");ASSERT_NE(snapshot(),nullptr);
    auto* extra=element("joint",root);attr(extra,"id","inactive");attr(extra,"type","spherical");attr(extra,"body-a","anchor");attr(extra,"body-b","bob");attr(extra,"enabled","false");
    ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics(root),world);ASSERT_TRUE(scene3d_physics_advance(world,0,&state,&error));
    ASSERT_EQ(state.joint_count,2u);EXPECT_EQ(state.tick,160u);EXPECT_DOUBLE_EQ(state.joints[0].coordinate,angle);EXPECT_FALSE(state.joints[1].enabled);
}
TEST_F(Scene3dTest, ReentrantJointEditRejectsBeforeAnyWorldOrSnapshotMutation) {
    auto* config=element("physics",root);attr(config,"gravity","0 0 0");attr(config,"timestep",".01");
    auto* joint=element("joint",root);attr(joint,"id","hinge");attr(joint,"type","hinge");attr(joint,"body-a","anchor");attr(joint,"body-b","bob");
    attr(joint,"motor","true");attr(joint,"motor-speed","1");attr(joint,"motor-max-force","1");
    auto* anchor=element("rigid-body",root);attr(anchor,"id","anchor");attr(anchor,"type","fixed");
    auto* bob=element("rigid-body",root);attr(bob,"id","bob");attr(bob,"type","dynamic");
    auto* shape=element("collider",bob);attr(shape,"id","shape");attr(shape,"shape","sphere");
    struct Owner {
        Scene3dRuntime* runtime=nullptr;Scene3dPhysics* world=nullptr;
        ~Owner(){scene3d_physics_destroy(world);scene3d_runtime_destroy(runtime);}
    } owner;
    owner.runtime=scene3d_runtime_create(root);ASSERT_NE(owner.runtime,nullptr);char diagnostic[256]={};
    owner.world=scene3d_physics_create(root,diagnostic,sizeof(diagnostic),false,owner.runtime);ASSERT_NE(owner.world,nullptr)<<diagnostic;
    using Fixture = decltype(this);
    struct Probe {Fixture fixture;DomElement* joint;Scene3dPhysics* world;bool seen;Scene3dPhysicsRefresh result;};
    Probe probe={this,joint,owner.world,false,SCENE3D_PHYSICS_KEEP};
    ASSERT_TRUE(scene3d_runtime_bind(owner.runtime,SCENE3D_TICK_ANIMATION,&probe,[](void* opaque,double){
        auto* p=(Probe*)opaque;if(!p->seen){p->fixture->attr(p->joint,"motor-speed","-1");char message[256]={};
            p->result=scene3d_physics_refresh(p->world,p->fixture->root,message,sizeof(message));p->seen=true;}
        return SCENE3D_TICK_ACTIVE;
    }));
    ASSERT_TRUE(scene3d_runtime_step(owner.runtime,1));EXPECT_TRUE(probe.seen);EXPECT_EQ(probe.result,SCENE3D_PHYSICS_REJECT);
    PhysicsState state={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(owner.world,0,&state,&error));
    ASSERT_EQ(state.joint_count,1u);EXPECT_GT(state.joints[0].coordinate,0);
    attr(joint,"motor-speed","1");EXPECT_EQ(scene3d_physics_refresh(owner.world,root,diagnostic,sizeof(diagnostic)),SCENE3D_PHYSICS_KEEP);
    scene3d_runtime_unbind(owner.runtime,SCENE3D_TICK_ANIMATION,&probe);
    ASSERT_TRUE(scene3d_physics_advance(owner.world,5,&state,&error));EXPECT_GT(state.joints[0].coordinate,0);
}
TEST_F(Scene3dTest, AuthoredMotionRolesRetainWorldClockAndRejectInvalidTransitions) {
    auto* config=element("physics",root);attr(config,"gravity","0 0 0");attr(config,"timestep",".01");attr(config,"state","paused");
    auto* body=element("rigid-body",root);attr(body,"id","moving");attr(body,"type","kinematic-velocity");attr(body,"linear-velocity","1 0 0");
    auto* shape=element("collider",body);attr(shape,"id","shape");attr(shape,"shape","box");mesh("box","#ff9933","basic",body);
    ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);auto* runtime=scene3d_runtime(root);PhysicsState state={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(physics,10,&state,&error));EXPECT_NEAR(state.bodies[0].pose.position.x,.1,1e-12);
    attr(body,"type","dynamic");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics(root),physics);EXPECT_EQ(scene3d_runtime(root),runtime);
    ASSERT_TRUE(scene3d_physics_advance(physics,10,&state,&error));EXPECT_EQ(state.tick,20u);EXPECT_NEAR(state.bodies[0].pose.position.x,.2,1e-12);
    attr(body,"type","fixed");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,20u);EXPECT_DOUBLE_EQ(state.bodies[0].velocity.x,1);
    attr(body,"linear-velocity","0 0 0");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics(root),physics);
    ASSERT_TRUE(scene3d_physics_advance(physics,10,&state,&error));EXPECT_EQ(state.tick,30u);EXPECT_NEAR(state.bodies[0].pose.position.x,.2,1e-12);
    EXPECT_DOUBLE_EQ(plen(state.bodies[0].velocity),0);
    attr(body,"type","dynamic");attr(config,"gravity","0 -10 0");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));EXPECT_EQ(state.tick,31u);EXPECT_NEAR(state.bodies[0].pose.position.y,-.001,1e-12);
}
TEST_F(Scene3dTest, SharedPoseSamplingAppliesOverridesBeforeChildTransformsAndKeepsBindPosesAuthored) {
    auto* parent=element("group",root);attr(parent,"position","1 2 3");attr(parent,"rotation","0 0 1.5707963267948966");
    auto* bone=element("bone",parent);attr(bone,"position","1 0 0");Scene3dMatrix world={};bool visible=false;
    ASSERT_TRUE(scene3d_world_pose(root,bone,nullptr,nullptr,nullptr,&world,&visible));
    EXPECT_NEAR(world.v[12],1,1e-6);EXPECT_NEAR(world.v[13],3,1e-6);EXPECT_NEAR(world.v[14],3,1e-6);EXPECT_TRUE(visible);
    struct Override {DomElement* node;Scene3dMatrix pose;};Override override={parent,scene3d_transform({10,20,30},{},{1,1,1})};
    auto replace=[](void* owner,DomElement* node,Scene3dMatrix* matrix){auto* selected=(Override*)owner;
        if(node!=selected->node)return false;*matrix=selected->pose;return true;};
    ASSERT_TRUE(scene3d_world_pose(root,bone,nullptr,replace,&override,&world,&visible));
    EXPECT_FLOAT_EQ(world.v[12],11);EXPECT_FLOAT_EQ(world.v[13],20);EXPECT_FLOAT_EQ(world.v[14],30);
    ASSERT_TRUE(scene3d_world_pose(root,bone,nullptr,replace,&override,&world,&visible,true));
    EXPECT_NEAR(world.v[12],1,1e-6);EXPECT_NEAR(world.v[13],3,1e-6);
    attr(parent,"visible","false");ASSERT_TRUE(scene3d_world_pose(root,bone,nullptr,replace,&override,&world,&visible));EXPECT_FALSE(visible);
    auto* outside=element("bone");Scene3dMatrix retained=world;
    EXPECT_FALSE(scene3d_world_pose(root,outside,nullptr,replace,&override,&world,&visible));EXPECT_EQ(memcmp(world.v,retained.v,sizeof(world.v)),0);
}
TEST_F(Scene3dTest, PhysicalBonesUseBindOffsetsAndTheExistingSkinPalette) {
    attr(root,"background","#000000");attr(camera,"type","orthographic");attr(camera,"view_height","4");
    attr(camera,"position","0 1 4");attr(camera,"target","0 1 0");
    auto* config=element("physics",root);attr(config,"gravity","0 -10 0");attr(config,"timestep",".05");attr(config,"state","paused");
    auto* rig=element("skeleton",root);attr(rig,"id","rig");auto* base=element("bone",rig);attr(base,"id","base-bone");attr(base,"position","0 1 0");
    auto* tip=element("bone",base);attr(tip,"id","tip-bone");attr(tip,"position","0 1 0");
    attr(base,"physics-body","base-body");attr(tip,"physics-body","tip-body");attr(base,"physics-offset","0 .5 0");attr(tip,"physics-offset","0 .5 0");
    attr(base,"inverse-bind-matrix","1 0 0 0 0 1 0 0 0 0 1 0 0 -1 0 1");
    attr(tip,"inverse-bind-matrix","1 0 0 0 0 1 0 0 0 0 1 0 0 -2 0 1");
    auto* ribbon=mesh("buffer","#ff9933");attr(ribbon,"skeleton","rig");auto* geometry=ribbon->first_child->as_element();
    attr(geometry,"positions","-.2 1 0 .2 1 0 .2 2 0 -.2 2 0");attr(geometry,"indices","0 1 2 0 2 3");
    attr(geometry,"skin-indices","0 0 0 0 0 0 0 0 1 0 0 0 1 0 0 0");attr(geometry,"skin-weights","1 0 0 0 1 0 0 0 1 0 0 0 1 0 0 0");
    auto* joint=element("joint",root);attr(joint,"id","link");attr(joint,"type","distance");attr(joint,"body-a","base-body");attr(joint,"body-b","tip-body");attr(joint,"length","1");
    for(unsigned i=0;i<2;i++) {
        auto* body=element("rigid-body",root);attr(body,"id",i?"tip-body":"base-body");attr(body,"type","dynamic");attr(body,"position",i?"0 2.5 0":"0 1.5 0");
        auto* shape=element("collider",body);attr(shape,"id",i?"tip-shape":"base-shape");attr(shape,"shape","sphere");attr(shape,"radius",".1");
    }
    pixel(snapshot(),64,48,255,153,51);auto* world=scene3d_physics(root);PhysicsState state={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(world,10,&state,&error));EXPECT_EQ(state.tick,10u);EXPECT_NEAR(state.bodies[0].pose.position.y,.125,1e-10);
    Scene3dMatrix bone_pose={};ASSERT_TRUE(scene3d_physics_pose(world,base,&bone_pose));EXPECT_NEAR(bone_pose.v[13],-.375,1e-6);
    ASSERT_TRUE(scene3d_physics_pose(world,tip,&bone_pose));EXPECT_NEAR(bone_pose.v[13],.625,1e-6);
    ImageSurface* fallen=snapshot();pixel(fallen,64,92,255,153,51);pixel(fallen,64,48,0,0,0);
    uint8_t expected[128*128*4];memcpy(expected,fallen->pixels,sizeof(expected));
    // an independent authored-pose control uses the same immutable bind matrices and no physical bone overlay.
    attr(base,"physics-enabled","false");attr(tip,"physics-enabled","false");attr(base,"position","0 -.375 0");
    ImageSurface* control=snapshot();ASSERT_NE(control,nullptr);EXPECT_EQ(memcmp(expected,control->pixels,sizeof(expected)),0);
    EXPECT_EQ(scene3d_physics(root),world);ASSERT_TRUE(scene3d_physics_advance(world,0,&state,&error));EXPECT_EQ(state.tick,10u);
    attr(base,"physics-body","tip-body");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_EQ(scene3d_physics(root),world);
    ASSERT_TRUE(scene3d_physics_advance(world,0,&state,&error));EXPECT_EQ(state.tick,10u);
}
TEST_F(Scene3dTest, PhysicalBoneFramesRoundTripRotatedOffsetsAndOwnTheRigidPose) {
    auto* config=element("physics",root);attr(config,"gravity","0 0 0");attr(config,"state","paused");
    auto* rig=element("skeleton",root);attr(rig,"id","rig");auto* bone=element("bone",rig);attr(bone,"id","bone");
    attr(bone,"physics-body","body");attr(bone,"physics-offset",".5 .1 -.2");attr(bone,"physics-rotation",".2 .3 .4");
    auto* body=element("rigid-body",root);attr(body,"id","body");attr(body,"type","dynamic");attr(body,"position","2 3 4");attr(body,"rotation",".4 -.3 .7");
    auto* shape=element("collider",body);attr(shape,"id","shape");attr(shape,"shape","box");ASSERT_NE(snapshot(),nullptr);
    auto* physics=scene3d_physics(root);Scene3dMatrix bone_pose={},body_pose={};ASSERT_TRUE(scene3d_physics_pose(physics,bone,&bone_pose));
    ASSERT_TRUE(scene3d_physics_pose(physics,body,&body_pose));Scene3dMatrix offset=scene3d_transform({.5f,.1f,-.2f},{.2f,.3f,.4f},{1,1,1});
    Scene3dMatrix reconstructed=scene3d_multiply(bone_pose,offset);for(unsigned i=0;i<16;i++)EXPECT_NEAR(reconstructed.v[i],body_pose.v[i],2e-6);
    auto* clip=element("animation-clip",root);attr(clip,"id","scale");attr(clip,"autoplay","true");attr(clip,"duration","1");
    auto* track=element("keyframe-track",clip);attr(track,"path","bone.scale");attr(track,"type","vector");attr(track,"times","0 1");attr(track,"values","1 1 1 2 1 1");
    ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_animation_seek(scene3d_animations(root),.5));ASSERT_NE(snapshot(),nullptr);
    Scene3dMatrix animated={};bool visible=false;ASSERT_TRUE(scene3d_world_pose(root,bone,scene3d_animations(root),nullptr,nullptr,&animated,&visible));
    EXPECT_NEAR(animated.v[0],1.5,1e-6);Scene3dMatrix retained={};ASSERT_TRUE(scene3d_physics_pose(physics,bone,&retained));
    for(unsigned i=0;i<16;i++)EXPECT_NEAR(retained.v[i],bone_pose.v[i],1e-6);
    attr(bone,"physics-enabled","false");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics(root),physics);EXPECT_FALSE(scene3d_physics_pose(physics,bone,&bone_pose));
}

TEST_F(Scene3dTest, RagdollModesRetainMeasuredVelocityAndRecoverToAMovingAnimation) {
    auto rig=ragdoll_stage();ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);auto* runtime=scene3d_runtime(root);
    PhysicsState state={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));
    EXPECT_NEAR(state.bodies[0].pose.position.y,2.25,1e-6);EXPECT_EQ(state.bodies[0].motion,PHYSICS_KINEMATIC_POSITION);EXPECT_FALSE(state.joints[0].enabled);
    ASSERT_TRUE(scene3d_physics_advance(physics,2,&state,&error));EXPECT_EQ(state.tick,2u);
    EXPECT_NEAR(state.bodies[0].pose.position.x,.2,1e-6);EXPECT_NEAR(state.bodies[0].velocity.x,1,1e-6);
    PhysicsPose before=state.bodies[0].pose;attr(rig.control,"mode","physical");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,2u);EXPECT_EQ(state.bodies[0].motion,PHYSICS_DYNAMIC);
    EXPECT_DOUBLE_EQ(state.bodies[0].pose.position.x,before.position.x);EXPECT_DOUBLE_EQ(state.bodies[0].pose.position.y,before.position.y);EXPECT_TRUE(state.joints[0].enabled);
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));EXPECT_NEAR(state.bodies[0].pose.position.x,.3,1e-6);EXPECT_NEAR(state.bodies[0].pose.position.y,2.15,1e-6);
    before=state.bodies[0].pose;attr(rig.control,"mode","recover");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,3u);EXPECT_DOUBLE_EQ(state.bodies[0].pose.position.y,before.position.y);
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));EXPECT_NEAR(state.bodies[0].pose.position.x,.35,1e-6);EXPECT_NEAR(state.bodies[0].pose.position.y,2.2,1e-6);
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));EXPECT_NEAR(state.bodies[0].pose.position.x,.5,1e-6);EXPECT_NEAR(state.bodies[0].pose.position.y,2.25,1e-6);
    Scene3dMatrix bone={};ASSERT_TRUE(scene3d_physics_pose(physics,rig.base,&bone));EXPECT_NEAR(bone.v[13],2,1e-6);
    attr(camera,"fov","75");ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_physics(root),physics);EXPECT_EQ(scene3d_runtime(root),runtime);
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));EXPECT_EQ(state.tick,6u);EXPECT_NEAR(state.bodies[0].pose.position.x,.6,1e-6);
    Scene3dRuntimeStats stats={};ASSERT_TRUE(scene3d_runtime_stats(runtime,&stats));EXPECT_EQ(stats.ticks,state.tick);
}
TEST_F(Scene3dTest, RagdollSamplingUsesTheUpcomingKinematicParentTarget) {
    auto* parent=element("rigid-body",root);attr(parent,"id","carrier");attr(parent,"type","kinematic-position");
    auto* shape=element("collider",parent);attr(shape,"id","carrier-shape");attr(shape,"shape","box");
    auto rig=ragdoll_stage(parent);ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);
    PhysicsState state={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));
    PhysicsCommand command={};command.kind=PHYSICS_TARGET;command.body=state.bodies[0].id;command.pose={{3,0,0},{0,0,0,1}};
    ASSERT_TRUE(scene3d_physics_apply(physics,&command,1,&error));ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));
    EXPECT_TRUE(state.bodies[0].target_set);EXPECT_DOUBLE_EQ(state.bodies[0].target.position.x,3);
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));
    EXPECT_NEAR(state.bodies[0].pose.position.x,3,1e-6);EXPECT_NEAR(state.bodies[1].pose.position.x,3.1,1e-6);
    EXPECT_NEAR(state.bodies[1].velocity.x,31,1e-5);EXPECT_NEAR(state.bodies[2].pose.position.x,3.1,1e-6);
    // rejected membership edits keep the existing world and its achieved pose.
    attr(rig.control,"bones","base base");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_EQ(scene3d_physics(root),physics);
    attr(rig.control,"bones","base tip");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,1u);
}
TEST_F(Scene3dTest, RagdollRecoverySlerpsTheShortestArcAndRejectsNonrigidTargets) {
    auto rig=ragdoll_stage();attr(rig.config,"gravity","0 0 0");attr(rig.control,"mode","physical");ASSERT_NE(snapshot(),nullptr);
    auto* physics=scene3d_physics(root);PhysicsState state={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));
    attr(rig.base,"quaternion","0 0 -.7071067811865475 -.7071067811865475");attr(rig.control,"mode","recover");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));EXPECT_NEAR(fabs(state.bodies[0].pose.rotation.z),sin(acos(-1.0)/8),1e-6);
    EXPECT_NEAR(fabs(state.bodies[0].pose.rotation.w),cos(acos(-1.0)/8),1e-6);
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));EXPECT_NEAR(fabs(state.bodies[0].pose.rotation.z),sqrt(.5),1e-6);
    attr(rig.base,"scale","2 1 1");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_EQ(scene3d_physics(root),physics);
    attr(rig.base,"scale","1 1 1");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,3u);
}
TEST_F(Scene3dTest, RagdollActivationKeepsMeasuredAngularAndOffsetVelocity) {
    auto rig=ragdoll_stage();attr(rig.track,"path","base.quaternion");attr(rig.track,"type","quaternion");attr(rig.track,"values","0 0 0 1 0 0 .7071067811865475 .7071067811865475");
    ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);PhysicsState state={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(physics,2,&state,&error));PhysicsBodyState before[2]={state.bodies[0],state.bodies[1]};
    EXPECT_NEAR(before[0].angular_velocity.z,acos(-1.0)/20,1e-6);EXPECT_GT(fabs(before[0].velocity.x),.03);
    EXPECT_GT(fabs(before[1].velocity.x),fabs(before[0].velocity.x));
    attr(rig.control,"mode","physical");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));
    for(size_t i=0;i<2;i++) {
        EXPECT_EQ(memcmp(&state.bodies[i].pose,&before[i].pose,sizeof(PhysicsPose)),0);
        EXPECT_EQ(memcmp(&state.bodies[i].velocity,&before[i].velocity,sizeof(PhysicsVec)),0);
        EXPECT_EQ(memcmp(&state.bodies[i].angular_velocity,&before[i].angular_velocity,sizeof(PhysicsVec)),0);
    }
}
TEST_F(Scene3dTest, RagdollSeekReplaysAuthoredAnimationAndKeepsTheSceneOwner) {
    ragdoll_stage();ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);auto* runtime=scene3d_runtime(root);
    auto* previous_animation=scene3d_animations(root);PhysicsState state={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(physics,7,&state,&error));PhysicsBodyState expected[2]={state.bodies[0],state.bodies[1]};
    ASSERT_TRUE(scene3d_seek(root,7));EXPECT_EQ(scene3d_physics(root),physics);EXPECT_EQ(scene3d_runtime(root),runtime);
    EXPECT_NE(scene3d_animations(root),previous_animation);ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,7u);
    for(size_t i=0;i<2;i++){EXPECT_EQ(memcmp(&state.bodies[i].pose,&expected[i].pose,sizeof(PhysicsPose)),0);EXPECT_EQ(memcmp(&state.bodies[i].velocity,&expected[i].velocity,sizeof(PhysicsVec)),0);}
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));EXPECT_NEAR(state.bodies[0].pose.position.x,.8,1e-6);
    ASSERT_TRUE(scene3d_seek(root,0));ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,0u);
    EXPECT_NEAR(state.bodies[0].pose.position.x,0,1e-6);EXPECT_DOUBLE_EQ(plen(state.bodies[0].velocity),0);
}
TEST_F(Scene3dTest, RagdollSeekReplaysPhysicalAndRecoveryModes) {
    auto rig=ragdoll_stage();attr(rig.control,"mode","physical");ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);
    PhysicsState state={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(physics,5,&state,&error));PhysicsPose expected=state.bodies[0].pose;
    ASSERT_TRUE(scene3d_seek(root,5));ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(memcmp(&state.bodies[0].pose,&expected,sizeof(expected)),0);
    attr(rig.control,"mode","recover");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_seek(root,1));
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_NEAR(state.bodies[0].pose.position.x,.05,1e-6);
    EXPECT_NEAR(state.bodies[0].pose.position.y,(8+2.25)*.5,1e-6);EXPECT_EQ(state.tick,1u);
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));EXPECT_NEAR(state.bodies[0].pose.position.x,.2,1e-6);EXPECT_NEAR(state.bodies[0].pose.position.y,2.25,1e-6);
}
TEST_F(Scene3dTest, FailedRagdollReplayKeepsThePublishedWorldAndAnimation) {
    auto rig=ragdoll_stage();auto* scale=element("keyframe-track",rig.clip);attr(scale,"path","base.scale");attr(scale,"type","vector");
    attr(scale,"times","0 1");attr(scale,"values","1 1 1 2 1 1");ASSERT_NE(snapshot(),nullptr);
    auto* physics=scene3d_physics(root);auto* animation=scene3d_animations(root);auto* action=scene3d_animation_action(animation,"walk");
    PhysicsState state={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));PhysicsPose retained=state.bodies[0].pose;
    EXPECT_FALSE(scene3d_seek(root,5));EXPECT_EQ(scene3d_physics(root),physics);EXPECT_EQ(scene3d_animations(root),animation);EXPECT_DOUBLE_EQ(action->time,0);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,0u);EXPECT_EQ(memcmp(&state.bodies[0].pose,&retained,sizeof(retained)),0);
    Scene3dRuntimeStats stats={};ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root),&stats));EXPECT_FALSE(stats.faulted);EXPECT_EQ(stats.ticks,0u);
    ASSERT_NE(snapshot(),nullptr);attr(scale,"values","1 1 1 1 1 1");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_seek(root,5));
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&state,&error));EXPECT_EQ(state.tick,5u);EXPECT_NEAR(state.bodies[0].pose.position.x,.5,1e-6);
}
TEST_F(Scene3dTest, RagdollVelocityParentSamplingUsesTheMassCentreOrbit) {
    auto* parent=element("rigid-body",root);attr(parent,"id","carrier");attr(parent,"type","kinematic-velocity");attr(parent,"angular-velocity","0 0 1");
    auto* shape=element("collider",parent);attr(shape,"id","carrier-shape");attr(shape,"shape","box");attr(shape,"position","1 0 0");
    ragdoll_stage(parent);ASSERT_NE(snapshot(),nullptr);auto* physics=scene3d_physics(root);PhysicsState state={};PhysicsError error={};
    ASSERT_TRUE(scene3d_physics_advance(physics,1,&state,&error));
    EXPECT_NEAR(state.bodies[0].pose.position.x,1-cos(.1),1e-12);EXPECT_NEAR(state.bodies[0].pose.position.y,-sin(.1),1e-12);
    EXPECT_NEAR(state.bodies[1].pose.position.x,1-cos(.1)+.1*cos(.1)-2.25*sin(.1),1e-6);
    EXPECT_NEAR(state.bodies[1].pose.position.y,-sin(.1)+.1*sin(.1)+2.25*cos(.1),1e-6);
}

TEST_F(Scene3dTest, NavigationGeometrySnapshotsWorldTransformsWithoutProjectionAndIgnoreCameraEdits) {
    auto* resources=element("resources",root);auto* geometry=element("geometry",resources);attr(geometry,"id","shared");attr(geometry,"type","buffer");
    attr(geometry,"positions","0 0 0 0 0 2 2 0 0");
    auto* parent=element("group",root);attr(parent,"position","4 3 2");attr(parent,"scale","2 1 3");
    auto* first=element("mesh",parent);attr(first,"id","floor");attr(first,"geometry","shared");attr(first,"position","1 0 0");
    auto* second=element("mesh",root);attr(second,"id","obstacle");attr(second,"geometry","shared");
    Scene3dNavigationSelection selections[]={{"floor",true,7,2},{"obstacle",false,1,0}};
    Scene3dNavigationGeometry geometry_copy;lam::ArrayList<DomNodeRef> refs;char diagnostic[256]={};Scene3dStats stats={};
    ASSERT_TRUE(scene3d_collect_navigation_geometry(root,selections,2,&geometry_copy,&refs,diagnostic,sizeof(diagnostic)))<<diagnostic;
    EXPECT_FALSE(scene3d_stats(root,&stats));EXPECT_EQ(scene3d_runtime(root),nullptr);ASSERT_EQ(geometry_copy.triangles.size(),2u);EXPECT_EQ(refs.size(),4u);
    const auto& t=geometry_copy.triangles[0];EXPECT_DOUBLE_EQ(t.vertices[0].x,6);EXPECT_DOUBLE_EQ(t.vertices[0].y,3);EXPECT_DOUBLE_EQ(t.vertices[1].z,8);
    EXPECT_DOUBLE_EQ(t.vertices[2].x,10);EXPECT_EQ(t.groups,7u);EXPECT_DOUBLE_EQ(t.cost,2);EXPECT_TRUE(t.walkable);EXPECT_FALSE(geometry_copy.triangles[1].walkable);
    NavigationBakeDesc bake_desc={geometry_copy.triangles.data(),geometry_copy.triangles.size(),{{0,-1,0},{12,8,10},1,.125,0,1.5,.375,acos(-1.0)/4,1024,4096,1000000},nullptr,nullptr};
    NavigationBake* bake=nullptr;NavigationError error={};ASSERT_TRUE(navigation_bake_create(&bake_desc,&bake,&error))<<(error.message?error.message:"");
    NavigationBakeStats baked={};EXPECT_TRUE(navigation_bake_stats(bake,&baked));EXPECT_GT(baked.cells,0u);navigation_bake_destroy(bake);EXPECT_FALSE(scene3d_stats(root,&stats));
    Scene3dNavigationGeometry equivalent;attr(camera,"position","9 8 7");
    ASSERT_TRUE(scene3d_collect_navigation_geometry(root,selections,2,&equivalent,nullptr,diagnostic,sizeof(diagnostic)))<<diagnostic;
    EXPECT_STREQ(geometry_copy.source_hash,equivalent.source_hash);
    attr(first,"position","2 0 0");ASSERT_TRUE(scene3d_collect_navigation_geometry(root,selections,2,&equivalent,nullptr,diagnostic,sizeof(diagnostic)));
    EXPECT_STRNE(geometry_copy.source_hash,equivalent.source_hash);EXPECT_DOUBLE_EQ(geometry_copy.triangles[0].vertices[0].x,6);
}
TEST_F(Scene3dTest, NavigationGeometryRejectsAmbiguousAndPosedSourcesWithoutReplacingAnOwnedSnapshot) {
    auto* source=buffer_quad();attr(source,"id","floor");Scene3dNavigationSelection selection={"floor",true,UINT32_MAX,1};
    Scene3dNavigationGeometry copied;char diagnostic[256]={};
    ASSERT_TRUE(scene3d_collect_navigation_geometry(root,&selection,1,&copied,nullptr,diagnostic,sizeof(diagnostic)))<<diagnostic;
    char retained[65];memcpy(retained,copied.source_hash,sizeof(retained));
    attr(source,"instance-count","2");EXPECT_FALSE(scene3d_collect_navigation_geometry(root,&selection,1,&copied,nullptr,diagnostic,sizeof(diagnostic)));
    EXPECT_NE(strstr(diagnostic,"instance snapshot"),nullptr);EXPECT_STREQ(copied.source_hash,retained);EXPECT_EQ(copied.triangles.size(),2u);
    attr(source,"instance-count","1");attr(source,"skeleton","rig");EXPECT_FALSE(scene3d_collect_navigation_geometry(root,&selection,1,&copied,nullptr,diagnostic,sizeof(diagnostic)));
    attr(source,"skeleton","");auto* duplicate=element("mesh",root);attr(duplicate,"id","floor");
    EXPECT_FALSE(scene3d_collect_navigation_geometry(root,&selection,1,&copied,nullptr,diagnostic,sizeof(diagnostic)));EXPECT_NE(strstr(diagnostic,"ambiguous"),nullptr);
    EXPECT_STREQ(copied.source_hash,retained);
}
TEST_F(Scene3dTest, NavigationGeometryReaderEnforcesTheCallersVertexBudget) {
    auto* source=buffer_quad();auto* geometry=source->first_child->as_element();Scene3dGeometrySource decoded={};char diagnostic[256]={};
    Pool* pool=pool_create();ASSERT_NE(pool,nullptr);
    EXPECT_FALSE(scene3d_read_geometry(geometry,pool,&decoded,diagnostic,sizeof(diagnostic),3));
    ASSERT_TRUE(scene3d_read_geometry(geometry,pool,&decoded,diagnostic,sizeof(diagnostic),4))<<diagnostic;EXPECT_EQ(decoded.vertex_count,4u);EXPECT_EQ(decoded.index_count,6u);
    pool_destroy(pool);
}
TEST_F(Scene3dTest, NavigationAssetsRetainCompiledDataAcrossCameraAndGraphicsRecovery) {
    auto* asset=navigation_asset();mesh();ASSERT_NE(snapshot(),nullptr);
    auto* cache=scene3d_navigation(root);ASSERT_NE(cache,nullptr);uint64_t generation=0,current=0;
    ASSERT_TRUE(scene3d_navigation_generation(cache,"routes",&generation));Scene3dNavigationStats before={},after={};
    ASSERT_TRUE(scene3d_navigation_stats(cache,&before));EXPECT_EQ(before.compilations,1u);EXPECT_EQ(before.nodes,9u);EXPECT_EQ(before.edges,24u);
    Scene3dStats projected={},changed={};ASSERT_TRUE(scene3d_stats(root,&projected));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),3));
    attr(camera,"fov","70");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_navigation_stats(cache,&after));EXPECT_EQ(after.compilations,before.compilations);
    attr(asset,"data","{\"type\":\"grid\",\"size\":[4,3]}");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_stats(root,&changed));
    EXPECT_EQ(changed.projection_generation,projected.projection_generation);ASSERT_TRUE(scene3d_navigation_generation(cache,"routes",&current));EXPECT_GT(current,generation);
    generation=current;scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_navigation(root),cache);
    ASSERT_TRUE(scene3d_navigation_generation(cache,"routes",&current));EXPECT_EQ(current,generation);
    ASSERT_TRUE(scene3d_navigation_stats(cache,&after));EXPECT_EQ(after.compilations,2u);EXPECT_EQ(after.invalidations,1u);
    Scene3dRuntimeStats clock={};ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root),&clock));EXPECT_EQ(clock.ticks,3u);
}

TEST_F(Scene3dTest, NavigationAssetEditsPublishTogetherAndRetireStaleGenerations) {
    auto* resources=element("resources",root);auto* first=navigation_asset("a","{\"type\":\"grid\",\"size\":[3,3]}",resources);
    auto* second=navigation_asset("b","{\"type\":\"grid\",\"size\":[3,3]}",resources);ASSERT_NE(snapshot(),nullptr);
    auto* cache=scene3d_navigation(root);uint64_t a=0,b=0,current=0;
    ASSERT_TRUE(scene3d_navigation_generation(cache,"a",&a));ASSERT_TRUE(scene3d_navigation_generation(cache,"b",&b));
    attr(first,"data","{\"type\":\"grid\",\"size\":[4,3]}");attr(second,"data","{bad");
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"JSON object"),nullptr);
    ASSERT_TRUE(scene3d_navigation_generation(cache,"a",&current));EXPECT_EQ(current,a);ASSERT_TRUE(scene3d_navigation_generation(cache,"b",&current));EXPECT_EQ(current,b);
    Scene3dNavigationStats rejected={},repeated={};ASSERT_TRUE(scene3d_navigation_stats(cache,&rejected));EXPECT_EQ(rejected.nodes,18u);EXPECT_EQ(rejected.invalidations,0u);
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);ASSERT_TRUE(scene3d_navigation_stats(cache,&repeated));EXPECT_EQ(repeated.compilations,rejected.compilations);
    attr(second,"data","{\"type\":\"grid\",\"size\":[3,3]}");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_navigation_generation(cache,"a",&current));EXPECT_GT(current,a);a=current;
    ASSERT_TRUE(scene3d_navigation_generation(cache,"b",&current));EXPECT_EQ(current,b);
    attr(first,"data","{\"size\":[4,3],\"type\":\"grid\"}");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_navigation_generation(cache,"a",&current));EXPECT_EQ(current,a); // equivalent source order preserves paths
    attr(first,"revision","1");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_navigation_generation(cache,"a",&current));EXPECT_GT(current,a);a=current;
    ASSERT_TRUE(resources->remove_child(first));mutated();ASSERT_NE(snapshot(),nullptr);EXPECT_FALSE(scene3d_navigation_generation(cache,"a",&current));
    ASSERT_TRUE(resources->append_child(first));mutated();ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_navigation_generation(cache,"a",&current));EXPECT_GT(current,a);
}

TEST_F(Scene3dTest, NavigationAssetsFollowEquivalentTemplateRebuildsAndRejectInvalidPlacement) {
    navigation_asset();ASSERT_NE(snapshot(),nullptr);auto* cache=scene3d_navigation(root);uint64_t generation=0,current=0;
    ASSERT_TRUE(scene3d_navigation_generation(cache,"routes",&generation));auto* previous=root;
    root=element("scene");camera=element("camera",root);attr(camera,"type","perspective");attr(camera,"id","main");attr(camera,"position","0 0 4");attr(camera,"target","0 0 0");attr(camera,"fov","90");attr(root,"camera","main");
    auto* asset=navigation_asset();scene3d_follow_rebuild(&doc,previous,root);doc.root=lam::up(root);mutated();
    ASSERT_NE(snapshot(),nullptr);EXPECT_EQ(scene3d_navigation(root),cache);ASSERT_TRUE(scene3d_navigation_generation(cache,"routes",&current));EXPECT_EQ(current,generation);
    attr(asset,"position","1 0 0");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"world coordinates"),nullptr);
    ASSERT_TRUE(asset->remove_attribute("position"));mutated();ASSERT_NE(snapshot(),nullptr);
    auto* parent=asset->parent->as_element();ASSERT_TRUE(parent->remove_child(asset));ASSERT_TRUE(root->append_child(asset));mutated();
    EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"directly to scene resources"),nullptr);
    ASSERT_TRUE(scene3d_navigation_generation(cache,"routes",&current));EXPECT_EQ(current,generation);
}

TEST_F(Scene3dTest, NavigationRejectsReentrantAuthoredEditsBeforeCachePublication) {
    Scene3dNavigationOwner owner;auto* asset=navigation_asset();ASSERT_TRUE(owner.create(root));char diagnostic[256]={};
    auto* cache=owner.cache;auto* runtime=owner.runtime;uint64_t before=0,after=0;
    ASSERT_TRUE(scene3d_navigation_prepare(cache,root,diagnostic,sizeof(diagnostic)));
    ASSERT_TRUE(scene3d_navigation_generation(cache,"routes",&before));
    using Fixture=decltype(this);struct Probe {Fixture fixture;DomElement* asset;Scene3dNavigation* cache;bool seen,accepted;};Probe probe={this,asset,cache,false,true};
    ASSERT_TRUE(scene3d_runtime_bind(runtime,SCENE3D_TICK_ANIMATION,&probe,[](void* opaque,double){
        auto* p=(Probe*)opaque;if(!p->seen){p->fixture->attr(p->asset,"data","{\"type\":\"grid\",\"size\":[4,4]}");char diagnostic[256]={};
            p->accepted=scene3d_navigation_prepare(p->cache,p->fixture->root,diagnostic,sizeof(diagnostic));p->seen=true;}return SCENE3D_TICK_ACTIVE;
    }));
    ASSERT_TRUE(scene3d_runtime_step(runtime,1));EXPECT_TRUE(probe.seen);EXPECT_FALSE(probe.accepted);
    ASSERT_TRUE(scene3d_navigation_generation(cache,"routes",&after));EXPECT_EQ(before,after);
    scene3d_runtime_unbind(runtime,SCENE3D_TICK_ANIMATION,&probe);
    ASSERT_TRUE(scene3d_navigation_prepare(cache,root,diagnostic,sizeof(diagnostic)));
    ASSERT_TRUE(scene3d_navigation_generation(cache,"routes",&after));EXPECT_GT(after,before);
}

TEST_F(Scene3dTest, NavigationScenePackageReusesAssetsAndReportsStaleAndRejectedSources) {
    ASSERT_NE(load_page("test/scene3d/navigation.html"),nullptr);pump_js();
    ASSERT_FALSE(item_is_error(run_js("navRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.status==='complete'&&navState.cost===6&&navState.nodes.length===7&&navState.asset==='routes'").to_const()).asBool());
    auto* scene=dom_find_element_by_id(page->root->as_element(),"world");ASSERT_NE(scene,nullptr);
    EXPECT_EQ(scene3d_physics(scene),nullptr);EXPECT_EQ(scene3d_animations(scene),nullptr);
    Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(scene,&stats));EXPECT_EQ(stats.graphics.resources,0u);
    ASSERT_FALSE(item_is_error(run_js("globalThis.oldGeneration=navState.generation;navRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.compilations===4&&navState.queries===1&&navState.assets.length===4&&!navState.rejected").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("navRequest('road')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.status==='complete'&&navState.cost===2&&navState.nodes.join(',')==='a,b'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("navRequest('current',oldGeneration)")));pump_js();EXPECT_TRUE(ItemReader(run_js("navState===true").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('routes').setAttribute('data','{bad');navRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.rejected&&navState.assets[0].generation===oldGeneration&&typeof navState.diagnostic==='string'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("navRequest('current',oldGeneration)")));pump_js();EXPECT_TRUE(ItemReader(run_js("navState===false").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('routes').setAttribute('data',JSON.stringify({type:'grid',size:[3,3]}));navRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.status==='complete'&&navState.cost===2&&navState.generation!==oldGeneration").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("navRequest('current',oldGeneration)")));pump_js();EXPECT_TRUE(ItemReader(run_js("navState===false").to_const()).asBool());
}

TEST_F(Scene3dTest, TypedNavigationAssetsRetainGenerationsAcrossTemplateRedraws) {
    ASSERT_NE(load_page("test/scene3d/navigation-rerender.ls"),nullptr);pump_js();
    ASSERT_FALSE(item_is_error(run_js("navRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.status==='complete'&&navState.cost===6").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.oldGeneration=navState.generation;document.getElementById('redraw').click()")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("navRequest('current',oldGeneration)")));pump_js();EXPECT_TRUE(ItemReader(run_js("navState===true").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("navRequest('road')")));pump_js();EXPECT_TRUE(ItemReader(run_js("navState.status==='complete'&&navState.cost===2").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('open').click()")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("navRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.status==='complete'&&navState.cost===2&&navState.generation!==oldGeneration").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("navRequest('current',oldGeneration)")));pump_js();EXPECT_TRUE(ItemReader(run_js("navState===false").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("navRequest('surface')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.status==='complete'&&Math.abs(navState.length-Math.sqrt(2.5))<1e-12").to_const()).asBool());
}

TEST_F(Scene3dTest, NavigationGenerationsDoNotAliasAfterViewportReleaseOrAcrossViewports) {
    navigation_asset();ASSERT_NE(snapshot(),nullptr);uint64_t first=0,recreated=0,other=0;
    ASSERT_TRUE(scene3d_navigation_generation(scene3d_navigation(root),"routes",&first));
    scene3d_release_subtree(root);ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_navigation_generation(scene3d_navigation(root),"routes",&recreated));EXPECT_GT(recreated,first);
    auto* container=element("div");doc.root=lam::up(container);ASSERT_TRUE(container->append_child(root));
    auto* viewport=element("scene",container);auto* resources=element("resources",viewport);
    navigation_asset("routes","{\"type\":\"grid\",\"size\":[3,3]}",resources);
    Scene3dNavigationOwner owner;ASSERT_TRUE(owner.create(viewport));
    char diagnostic[256]={};ASSERT_TRUE(scene3d_navigation_prepare(owner.cache,viewport,diagnostic,sizeof(diagnostic)));
    ASSERT_TRUE(scene3d_navigation_generation(owner.cache,"routes",&other));EXPECT_GT(other,recreated);
}

TEST_F(Scene3dTest, SurfaceNavigationEditsCompareGeometryBeyondTheCentroidGraph) {
    auto* asset=navigation_asset("floor","{\"type\":\"mesh\",\"vertices\":[[0,0],[3,0],[0,3]],\"triangles\":[[0,1,2]]}",nullptr,"navigation-mesh");mesh();
    ASSERT_NE(snapshot(),nullptr);auto* cache=scene3d_navigation(root);uint64_t first=0,changed=0;
    ASSERT_TRUE(scene3d_navigation_generation(cache,"floor",&first));Scene3dStats before={},after={};ASSERT_TRUE(scene3d_stats(root,&before));
    Scene3dNavigationStats stats={};ASSERT_TRUE(scene3d_navigation_stats(cache,&stats));EXPECT_EQ(stats.vertices,3u);EXPECT_EQ(stats.nodes,1u);
    attr(camera,"fov","70");ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_navigation_stats(cache,&stats));EXPECT_EQ(stats.compilations,1u);
    // the centroid remains (1,1), but its triangle and nearest-surface queries change.
    attr(asset,"data","{\"type\":\"mesh\",\"vertices\":[[0,0],[6,0],[-3,3]],\"triangles\":[[0,1,2]]}");ASSERT_NE(snapshot(),nullptr);
    ASSERT_TRUE(scene3d_navigation_generation(cache,"floor",&changed));EXPECT_GT(changed,first);ASSERT_TRUE(scene3d_stats(root,&after));EXPECT_EQ(after.projection_generation,before.projection_generation);
    first=changed;attr(asset,"data","{\"type\":\"grid\",\"size\":[2,2]}");EXPECT_EQ(scene3d_snapshot(root,&ui,128,128,1),nullptr);EXPECT_NE(strstr(scene3d_diagnostic(root),"kind disagree"),nullptr);
    ASSERT_TRUE(scene3d_navigation_generation(cache,"floor",&changed));EXPECT_EQ(changed,first);
    attr(asset,"data","{\"type\":\"mesh\",\"vertices\":[[0,0],[6,0],[-3,3]],\"triangles\":[[0,1,2]]}");ASSERT_NE(snapshot(),nullptr);
    scene3d_context_lost(root);ASSERT_NE(snapshot(),nullptr);ASSERT_TRUE(scene3d_navigation_generation(cache,"floor",&changed));EXPECT_EQ(changed,first);
}

TEST_F(Scene3dTest, SurfaceNavigationScenePackageReturnsGroundedPathsAndVersions) {
    ASSERT_NE(load_page("test/scene3d/navigation.html"),nullptr);pump_js();
    ASSERT_FALSE(item_is_error(run_js("navRequest('surface')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.status==='complete'&&navState.asset==='floor'&&navState.nodes.length>0&&Math.abs(navState.length-Math.sqrt(2.5))<1e-12&&Math.abs(navState.cost-navState.length)<1e-12&&navState.portals.length+1===navState.nodes.length").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.floorGeneration=navState.generation;navRequest('ramp')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.status==='complete'&&navState.asset==='ramp'&&Math.abs(navState.length-(1.5+Math.sqrt(2)))<1e-12&&Math.abs(navState.cost-(1.5+2*Math.sqrt(2)))<1e-12&&navState.points.length>=4").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("navRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.assets.length===4&&navState.vertices===12&&navState.compilations===4&&!navState.rejected").to_const()).asBool());
    auto* scene=dom_find_element_by_id(page->root->as_element(),"world");ASSERT_NE(scene,nullptr);EXPECT_EQ(scene3d_physics(scene),nullptr);Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(scene,&stats));EXPECT_EQ(stats.graphics.resources,0u);
}
TEST_F(Scene3dTest, BakedNavigationScenePackageReusesClearanceAndVersionsProfileChanges) {
    ASSERT_NE(load_page("test/scene3d/navigation-bake.html"),nullptr);pump_js();
    ASSERT_FALSE(item_is_error(run_js("navRequest('bake')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.status==='complete'&&navState.asset==='clearance'&&navState.domain==='voxel_cells'&&navState.nodes.length===3&&navState.profile.radius===0.1&&navState.profile.height===1.5").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.clearanceGeneration=navState.generation;navRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.assets.length===1&&navState.compilations===1&&navState.nodes===4&&navState.edges===8&&!navState.rejected").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('main').setAttribute('position','1 0 4');navRequest('bake')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.generation===clearanceGeneration").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.bakeData=JSON.parse(document.getElementById('clearance').getAttribute('data'));bakeData.settings.height=1.25;document.getElementById('clearance').setAttribute('data',JSON.stringify(bakeData));navRequest('bake')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.generation>clearanceGeneration&&navState.profile.height===1.25").to_const()).asBool());
    auto* scene=dom_find_element_by_id(page->root->as_element(),"world");ASSERT_NE(scene,nullptr);EXPECT_EQ(scene3d_physics(scene),nullptr);Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(scene,&stats));EXPECT_EQ(stats.graphics.resources,0u);
    ASSERT_NE(scene3d_snapshot(scene,&ui,128,128,1),nullptr);scene3d_context_lost(scene);ASSERT_NE(scene3d_snapshot(scene,&ui,128,128,1),nullptr);
    uint64_t retained=0;ASSERT_TRUE(scene3d_navigation_generation(scene3d_navigation(scene),"clearance",&retained));
    EXPECT_EQ((int64_t)retained,ItemReader(run_js("navState.generation").to_const()).asInt());
    ASSERT_FALSE(item_is_error(run_js("globalThis.latestClearance=navState.generation;bakeData.settings.cell_size=0;document.getElementById('clearance').setAttribute('data',JSON.stringify(bakeData));navRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.rejected&&navState.assets[0].generation===latestClearance").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("bakeData.settings.cell_size=1;bakeData.triangles=[];document.getElementById('clearance').setAttribute('data',JSON.stringify(bakeData));navRequest('bake')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("navState.status==='unreachable'&&navState.points.length===0&&navState.generation>latestClearance&&navState.profile.frame==='y_up'").to_const()).asBool());
}
TEST_F(Scene3dTest, NavigationBakeJobsPublishWhilePausedAndRoundTripCompiledMetadata) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"),nullptr);pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobRequest('pause')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobCache.assets.length===1&&!jobCache.assets[0].ready&&jobCache.nodes===0").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();ASSERT_FALSE(item_is_error(run_js("globalThis.jobToken=jobState.token")));
    ASSERT_TRUE(wait_navigation_bake());EXPECT_TRUE(ItemReader(run_js("jobState.status==='ready'&&jobState.cells===36&&jobState.source_hash.length===64&&jobState.settings_hash.length===64").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('main').setAttribute('position','1 0 4');jobRequest('publish',jobToken)")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobState.status==='published'&&jobState.current&&Number.isInteger(jobState.generation)").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.source_hash===jobState.source_hash&&jobPath.settings_hash===jobState.settings_hash").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.firstPath=jobPath;jobRequest('export',jobToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("savedBake.format==='cells'&&savedBake.version===1&&savedBake.frame==='y_up'&&savedBake.cells.length===36&&savedBake.source_hash===jobPath.source_hash").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.savedText=JSON.stringify(savedBake);document.getElementById('routes').setAttribute('data',savedText);jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.source_hash===firstPath.source_hash&&jobPath.settings_hash===firstPath.settings_hash&&jobPath.length===firstPath.length&&jobPath.cost===firstPath.cost").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobState===true").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'").to_const()).asBool());
    auto* scene=dom_find_element_by_id(page->root->as_element(),"world");ASSERT_NE(scene,nullptr);Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(scene,&stats));EXPECT_EQ(stats.graphics.resources,0u);
    Scene3dRuntimeStats clock={};ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(scene),&clock));EXPECT_TRUE(clock.paused);EXPECT_EQ(clock.ticks,0u);
}
TEST_F(Scene3dTest, NavigationBakeJobsRejectSourceSettingsAndSupersededGenerations) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"),nullptr);pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('source-parent').setAttribute('position','0.5 0 0');jobRequest('publish',jobToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='stale'&&!jobState.current").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobData=JSON.parse(document.getElementById('routes').getAttribute('data'));jobData.settings.height=1.4;document.getElementById('routes').setAttribute('data',JSON.stringify(jobData));jobRequest('publish',jobToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='stale'").to_const()).asBool());ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();ASSERT_FALSE(item_is_error(run_js("globalThis.previousJob=jobState.token;jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.latestJob=jobState.token;jobToken=previousJob")));ASSERT_TRUE(wait_navigation_bake());EXPECT_TRUE(ItemReader(run_js("jobState.status==='stale'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('release',previousJob)")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobToken=latestJob")));ASSERT_TRUE(wait_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobState.status==='published'&&jobState.current").to_const()).asBool());
}
TEST_F(Scene3dTest, DirtyNavigationBakeJobsReuseTilesAndOwnReleasedBaseSnapshots) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"), nullptr);
    pump_js();
    ASSERT_FALSE(
        item_is_error(run_js("globalThis.bakeData=JSON.parse(document.getElementById('routes').getAttribute('data'));"
                             "bakeData.settings.representation='polygons';"
                             "bakeData.sources=['floor',{id:'obstacle',walkable:false}];"
                             "const obstacle=document.getElementById('floor').cloneNode(false);obstacle.id='obstacle';"
                             "obstacle.setAttribute('position','10 .5 10');obstacle.setAttribute('scale','.05 1 .05');"
                             "document.getElementById('source-parent').appendChild(obstacle);"
                             "document.getElementById('routes').setAttribute('data',JSON.stringify(bakeData))")));
    pump_js();
    ASSERT_TRUE(start_navigation_bake(true));
    ASSERT_FALSE(item_is_error(run_js("globalThis.baseToken=jobToken;globalThis.oldGeneration=jobState.generation;"
                                      "document.getElementById('obstacle').setAttribute('position','1.625 .5 1.625');"
                                      "jobRequest('read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("!jobCache.assets[0].ready").to_const()).asBool());
    ASSERT_FALSE(
        item_is_error(run_js("jobRequest('start',null,{mode:'dirty',base:baseToken,tile_size:2,max_dirty_tiles:1})")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobToken=jobState.token;jobRequest('release',baseToken)")));
    pump_js();
    ASSERT_TRUE(wait_navigation_bake());
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='ready'&&jobState.mode==='dirty'&&jobState.dirty_tiles===1&&"
                                  "jobState.raster_columns===4&&jobState.reused_columns===60&&jobState.cells<36")
                               .to_const())
                    .asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(
            run_js("jobState.status==='published'&&jobState.current&&jobState.generation!==oldGeneration").to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('export',jobToken)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.dirtyExport=JSON.stringify(savedBake)")));
    ASSERT_TRUE(start_navigation_bake(true));
    ASSERT_FALSE(item_is_error(run_js("jobRequest('export',jobToken)")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("JSON.stringify(savedBake)===dirtyExport").to_const()).asBool());
}
TEST_F(Scene3dTest, DirtyNavigationBakeJobsRejectStalePublicationAndRequireCompatibleBases) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"), nullptr);
    pump_js();
    ASSERT_TRUE(start_navigation_bake(true));
    ASSERT_FALSE(
        item_is_error(run_js("globalThis.baseToken=jobToken;globalThis.baseGeneration=jobState.generation;"
                             "jobRequest('start',null,{mode:'dirty',base:baseToken,tile_size:2,max_dirty_tiles:16})")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobToken=jobState.token")));
    ASSERT_TRUE(wait_navigation_bake());
    EXPECT_TRUE(
        ItemReader(
            run_js("jobState.status==='ready'&&jobState.dirty_tiles===0&&jobState.reused_columns===64").to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('source-parent').setAttribute('position','.125 0 0');"
                                      "jobRequest('publish',jobToken)")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='stale'&&!jobState.current").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js(
        "globalThis.bakeData=JSON.parse(document.getElementById('routes').getAttribute('data'));"
        "bakeData.settings.height=1.4;"
        "document.getElementById('routes').setAttribute('data',JSON.stringify(bakeData));"
        "jobRequest('start',null,{mode:'dirty',base:baseToken}).catch(error=>{globalThis.baseError=String(error)})")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("baseError.includes('settings')").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("!jobCache.assets[0].ready").to_const()).asBool());
}
TEST_F(Scene3dTest, DirtyNavigationBakeJobsExposeTileExhaustionWithoutReplacingPublishedData) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"), nullptr);
    pump_js();
    ASSERT_TRUE(start_navigation_bake(true));
    ASSERT_FALSE(
        item_is_error(run_js("globalThis.baseToken=jobToken;"
                             "document.getElementById('source-parent').setAttribute('position','.125 0 0');"
                             "jobRequest('start',null,{mode:'dirty',base:baseToken,tile_size:2,max_dirty_tiles:1})")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobToken=jobState.token")));
    ASSERT_TRUE(wait_navigation_bake());
    EXPECT_TRUE(
        ItemReader(
            run_js("jobState.status==='failed'&&jobState.generation===null&&jobState.diagnostic.includes('tile quota')")
                .to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='failed'&&!jobState.current").to_const()).asBool());
    // the old immutable result remains exportable, but cannot revive retired geometry.
    ASSERT_FALSE(item_is_error(run_js("jobRequest('export',baseToken)")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("savedBake.cells.length===36").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("!jobCache.assets[0].ready").to_const()).asBool());
}
TEST_F(Scene3dTest, DirtyNavigationRawStorageCannotHideBehindAnEmptyPublishedGraph) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"), nullptr);
    pump_js();
    ASSERT_FALSE(
        item_is_error(run_js("globalThis.bakeData=JSON.parse(document.getElementById('routes').getAttribute('data'));"
                             "bakeData.settings.radius=3;"
                             "document.getElementById('routes').setAttribute('data',JSON.stringify(bakeData))")));
    pump_js();
    ASSERT_TRUE(start_navigation_bake(true));
    EXPECT_TRUE(ItemReader(run_js("jobState.cells===0").to_const()).asBool());
    ASSERT_FALSE(
        item_is_error(run_js("globalThis.cached=document.getElementById('routes').cloneNode(false);cached.id='cached';"
                             "document.getElementById('routes').parentNode.appendChild(cached)")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobRequest('start',null,{},'cached')")));
    pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobToken=jobState.token")));
    ASSERT_TRUE(wait_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='published'").to_const()).asBool());
    ASSERT_FALSE(
        item_is_error(run_js("bakeData.settings.cell_size=.015625;"
                             "document.getElementById('routes').setAttribute('data',JSON.stringify(bakeData))")));
    pump_js();
    ASSERT_TRUE(start_navigation_bake(false));
    ASSERT_FALSE(
        item_is_error(run_js("jobRequest('publish',jobToken).catch(error=>{globalThis.quotaError=String(error)})")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("quotaError.includes('quota')").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobCache.nodes===0&&jobCache.storage_nodes===0&&jobCache.raw_cells===64").to_const())
                    .asBool());
    ASSERT_FALSE(item_is_error(run_js("cached.remove();jobRequest('publish',jobToken)")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='published'&&jobState.cells===0").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));
    pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobCache.raw_cells===65536&&jobCache.source_triangles===2").to_const()).asBool());
}
TEST_F(Scene3dTest, NavigationBakeJobsCancelAndTeardownWithoutPublishing) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"),nullptr);pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobToken=jobState.token;jobRequest('cancel',jobToken)")));pump_js();ASSERT_TRUE(wait_navigation_bake());
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='cancelled'").to_const()).asBool());ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='cancelled'&&jobState.generation===null").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));pump_js();EXPECT_TRUE(ItemReader(run_js("!jobCache.assets[0].ready&&jobCache.nodes===0").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();
    // document teardown cancels/joins this larger copied snapshot without a tick or poll.
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobData=JSON.parse(document.getElementById('routes').getAttribute('data'));jobData.settings.cell_size=0.05;document.getElementById('routes').setAttribute('data',JSON.stringify(jobData));jobRequest('start')")));pump_js();
}
TEST_F(Scene3dTest, NavigationBakeJobsBoundRetainedSnapshotsAndKeepFailedResultsUnpublished) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"),nullptr);pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.heldTokens=[];(async()=>{for(let i=0;i<8;i++){await jobRequest('start');heldTokens.push(jobState.token)}await jobRequest('start')})().catch(error=>{globalThis.jobLimit=String(error)})")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("heldTokens.length===8&&jobLimit.includes('eight retained jobs')").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.releaseIndex=0")));
    for(unsigned i=0;i<8;i++) {
        ASSERT_FALSE(item_is_error(run_js("globalThis.jobToken=heldTokens[releaseIndex++]")));ASSERT_TRUE(wait_navigation_bake());
        ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();
    }
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobData=JSON.parse(document.getElementById('routes').getAttribute('data'));jobData.settings.max_work=2;document.getElementById('routes').setAttribute('data',JSON.stringify(jobData));jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='failed'&&jobState.diagnostic.includes('work budget')").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobState.status==='failed'&&jobState.generation===null").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));pump_js();EXPECT_TRUE(ItemReader(run_js("!jobCache.assets[0].ready&&jobCache.nodes===0").to_const()).asBool());
}
TEST_F(Scene3dTest, NavigationBakeJobsValidateSourceIdentityAndSurviveGraphicsRecovery) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"),nullptr);pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("const old=document.getElementById('floor');const fresh=old.cloneNode(true);old.parentNode.replaceChild(fresh,old);jobRequest('publish',jobToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='stale'").to_const()).asBool());ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    auto* scene=dom_find_element_by_id(page->root->as_element(),"world");ASSERT_NE(scene,nullptr);scene3d_context_lost(scene);
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobState.status==='published'&&jobState.current").to_const()).asBool());
    ASSERT_NE(scene3d_snapshot(scene,&ui,128,128,1),nullptr);ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    auto* owner=scene3d_navigation(scene);Item clone=run_js("globalThis.nextWorld=document.getElementById('world').cloneNode(true);nextWorld");
    auto* next=(DomNode*)radiant_dom_unwrap_node(clone);ASSERT_NE(next,nullptr);ASSERT_TRUE(next->is_element());
    // retarget the retained service as a structural renderer rebuild does, before retiring its old root.
    scene3d_follow_rebuild(page,scene,next);
    ASSERT_FALSE(item_is_error(run_js("const previous=document.getElementById('world');previous.parentNode.replaceChild(nextWorld,previous)")));pump_js();
    EXPECT_EQ(scene3d_navigation(next->as_element()),owner);ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='stale'&&jobState.diagnostic.includes('root')").to_const()).asBool());
}
TEST_F(Scene3dTest, NavigationBakeJobsPublishAndReopenGenuineEmptyDomains) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"),nullptr);pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobData=JSON.parse(document.getElementById('routes').getAttribute('data'));jobData.sources=[{id:'floor',walkable:false}];document.getElementById('routes').setAttribute('data',JSON.stringify(jobData));jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());EXPECT_TRUE(ItemReader(run_js("jobState.cells===0").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobState.status==='published'&&jobState.current").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('export',jobToken)")));pump_js();EXPECT_TRUE(ItemReader(run_js("savedBake.cells.length===0").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('routes').setAttribute('data',JSON.stringify(savedBake));jobRequest('path').catch(error=>{globalThis.jobFailure=String(error)})")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobPath.status==='unreachable'&&jobPath.points.length===0").to_const()).asBool())
        <<ItemReader(run_js("(typeof jobFailure==='undefined'?'':jobFailure)+' '+JSON.stringify(savedBake)").to_const()).asString()->chars;
}
TEST_F(Scene3dTest, NavigationBakeJobsKeepPendingAndPublishedDataAcrossEquivalentTemplates) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs-rerender.ls"),nullptr);pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('redraw').click()")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("document.getElementById('lab').getAttribute('data-redraws')==='1'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobState.status==='published'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='published'").to_const()).asBool());ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.templateBakeGeneration=jobPath.generation;globalThis.templateBakeHash=jobPath.source_hash;document.getElementById('redraw').click()")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.generation===templateBakeGeneration&&jobPath.source_hash===templateBakeHash").to_const()).asBool());
}


TEST_F(Scene3dTest, PolygonNavigationBakeJobsPublishRegionQuotasAndReopenSavedCells) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"),nullptr);pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.bakeData=JSON.parse(document.getElementById('routes').getAttribute('data'));bakeData.settings.representation='polygons';document.getElementById('routes').setAttribute('data',JSON.stringify(bakeData));jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    EXPECT_TRUE(ItemReader(run_js("jobState.cells===36&&jobState.status==='ready'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.domain==='voxel_polygons'&&jobPath.profile.representation==='polygons'&&jobPath.region_count===1&&jobPath.nodes.length===1&&jobPath.points.length===2&&Math.abs(jobPath.length-Math.sqrt(8))<1e-12").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.firstPath=jobPath;jobRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobCache.nodes===1&&jobCache.edges===0&&jobCache.assets[0].ready").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('export',jobToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("savedBake.cells.length===36&&savedBake.settings.representation==='polygons'&&savedBake.settings_hash===firstPath.settings_hash").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('routes').setAttribute('data',JSON.stringify(savedBake));jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.domain==='voxel_polygons'&&jobPath.region_count===1&&jobPath.length===firstPath.length&&jobPath.cost===firstPath.cost&&jobPath.source_hash===firstPath.source_hash").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();
    auto* scene=dom_find_element_by_id(page->root->as_element(),"world");ASSERT_NE(scene,nullptr);Scene3dStats stats={};ASSERT_TRUE(scene3d_stats(scene,&stats));EXPECT_EQ(stats.graphics.resources,0u);
    ASSERT_NE(scene3d_snapshot(scene,&ui,128,128,1),nullptr);scene3d_context_lost(scene);ASSERT_NE(scene3d_snapshot(scene,&ui,128,128,1),nullptr);
    ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobPath.region_count===1&&jobPath.length===firstPath.length").to_const()).asBool());
}
TEST_F(Scene3dTest, PolygonNavigationBakeProfileEditsRejectStaleJobsAndRecountTheGraph) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"),nullptr);pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.bakeData=JSON.parse(document.getElementById('routes').getAttribute('data'));bakeData.settings.representation='polygons';document.getElementById('routes').setAttribute('data',JSON.stringify(bakeData));jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.oldToken=globalThis.jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("bakeData.settings.representation='cells';document.getElementById('routes').setAttribute('data',JSON.stringify(bakeData));jobRequest('publish',oldToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='stale'&&jobState.generation===null").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('start')")));pump_js();ASSERT_FALSE(item_is_error(run_js("globalThis.cellToken=globalThis.jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',cellToken)")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobCache.nodes===36&&jobCache.edges===120").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("bakeData.settings.representation='polygons';document.getElementById('routes').setAttribute('data',JSON.stringify(bakeData));jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.polyToken=globalThis.jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',polyToken)")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobCache.nodes===1&&jobCache.edges===0&&!jobCache.rejected").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobPath.domain==='voxel_polygons'&&jobPath.nodes.length===1").to_const()).asBool());
}

TEST_F(Scene3dTest, PolygonNavigationCacheRetainsTheCombinedBackingStorageQuota) {
    const char* data=R"json({"type":"bake","settings":{"low":[0,-1,0],"high":[128,4,256],"cell_size":1,"cell_height":0.125,"radius":0,"height":1.5,"max_step":0.375,"representation":"polygons"},"triangles":[[[0,0,0],[0,0,256],[128,0,256]],[[0,0,0],[128,0,256],[128,0,0]]]})json";
    auto* resources=element("resources",root);navigation_asset("first",data,resources,"navigation-bake");navigation_asset("second",data,resources,"navigation-bake");
    Scene3dNavigationOwner owner;ASSERT_TRUE(owner.create(root));char diagnostic[256]={};
    ASSERT_TRUE(scene3d_navigation_prepare(owner.cache,root,diagnostic,sizeof(diagnostic)))<<diagnostic;
    Scene3dNavigationStats stats={};ASSERT_TRUE(scene3d_navigation_stats(owner.cache,&stats));EXPECT_EQ(stats.nodes,2u);EXPECT_EQ(stats.assets,2u);EXPECT_EQ(stats.storage_nodes,(size_t)NAVIGATION_MAX_NODES);
    uint64_t before=0,after=0;ASSERT_TRUE(scene3d_navigation_generation(owner.cache,"first",&before));
    navigation_asset("overflow",data,resources,"navigation-bake");
    EXPECT_FALSE(scene3d_navigation_prepare(owner.cache,root,diagnostic,sizeof(diagnostic)));EXPECT_NE(strstr(diagnostic,"quota"),nullptr);
    ASSERT_TRUE(scene3d_navigation_stats(owner.cache,&stats));EXPECT_EQ(stats.nodes,2u);EXPECT_EQ(stats.assets,2u);
    ASSERT_TRUE(scene3d_navigation_generation(owner.cache,"first",&after));EXPECT_EQ(before,after);
}

TEST_F(Scene3dTest, PolygonNavigationBakePublicationPreservesBackingStorageAndCanRetryAfterRelease) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs.html"),nullptr);pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.bakeData=JSON.parse(document.getElementById('routes').getAttribute('data'));bakeData.settings.representation='polygons';document.getElementById('routes').setAttribute('data',JSON.stringify(bakeData));jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('export',jobToken)")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.cached=document.getElementById('routes').cloneNode(false);cached.id='cached';cached.setAttribute('data',JSON.stringify(savedBake));document.getElementById('routes').parentNode.appendChild(cached);bakeData.settings.cell_size=0.015625;bakeData.settings.radius=0;document.getElementById('routes').setAttribute('data',JSON.stringify(bakeData));jobRequest('start')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.jobToken=jobState.token")));ASSERT_TRUE(wait_navigation_bake());EXPECT_TRUE(ItemReader(run_js("jobState.status==='ready'&&jobState.cells===65536").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.publishError=null;(async()=>{try{await jobRequest('publish',jobToken)}catch(e){publishError=String(e)}})()")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("typeof publishError==='string'&&publishError.includes('quota')").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobCache.nodes===1&&jobCache.storage_nodes===36&&jobCache.assets.length===2").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("cached.remove();jobRequest('publish',jobToken)")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobState.status==='published'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobCache.nodes===1&&jobCache.storage_nodes===65536&&jobCache.assets.length===1").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();
}

TEST_F(Scene3dTest, LinkedNavigationJobsPublishSaveAndRetainExplicitTraversals) {
    ASSERT_NE(load_page("test/scene3d/navigation-links.html"),nullptr);pump_js();ASSERT_TRUE(start_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.links.length===1&&jobPath.links[0].id==='gap'&&jobPath.links[0].kind==='jump'&&jobPath.links[0].duration===0.4&&jobPath.links[0].start_point===0&&jobPath.links[0].end_point===1&&jobPath.points.length===2&&jobPath.cost===4").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.firstLinkedPath=jobPath;globalThis.linkData=JSON.parse(document.getElementById('routes').getAttribute('data'));linkData.links[0].disabled=true;document.getElementById('routes').setAttribute('data',JSON.stringify(linkData));jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.status==='unreachable'&&jobPath.links.length===0&&jobPath.generation>firstLinkedPath.generation&&jobPath.source_hash===firstLinkedPath.source_hash&&jobPath.settings_hash===firstLinkedPath.settings_hash").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobCache.assets[0].ready&&jobCache.assets[0].link_count===1&&jobCache.nodes===4&&jobCache.storage_nodes===12").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('export',jobToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("savedBake.links.length===1&&savedBake.links[0].id==='gap'&&!savedBake.links[0].disabled&&savedBake.cells.length===10").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('routes').setAttribute('data',JSON.stringify(savedBake));jobEndpoints={start:[5.5,0,2],end:[1.5,0,2]};jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.links.length===1&&jobPath.links[0].reverse&&jobPath.links[0].start[0]===5.5&&jobPath.cost===4").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('release',jobToken)")));pump_js();
    auto* scene=dom_find_element_by_id(page->root->as_element(),"world");ASSERT_NE(scene,nullptr);ASSERT_NE(scene3d_snapshot(scene,&ui,128,128,1),nullptr);scene3d_context_lost(scene);ASSERT_NE(scene3d_snapshot(scene,&ui,128,128,1),nullptr);
    ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.links[0].reverse").to_const()).asBool());
}
TEST_F(Scene3dTest, LinkedNavigationEditsRejectInvalidAttachmentsWithoutReplacingTheWorkingGeneration) {
    ASSERT_NE(load_page("test/scene3d/navigation-links.html"),nullptr);pump_js();ASSERT_TRUE(start_navigation_bake());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("globalThis.firstLinkedGeneration=jobPath.generation;globalThis.linkData=JSON.parse(document.getElementById('routes').getAttribute('data'));linkData.links[0].end=[100,0,100];document.getElementById('routes').setAttribute('data',JSON.stringify(linkData));jobRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobCache.rejected&&jobCache.assets[0].generation===firstLinkedGeneration&&jobCache.assets[0].ready&&jobCache.diagnostic.includes('attachment')").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("linkData.links[0].end=[5.5,0,2];linkData.links[0].disabled=true;document.getElementById('routes').setAttribute('data',JSON.stringify(linkData));jobRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("!jobCache.rejected&&jobCache.assets[0].ready&&jobCache.assets[0].generation>firstLinkedGeneration").to_const()).asBool())
        <<ItemReader(run_js("JSON.stringify({cache:jobCache,data:linkData})").to_const()).asString()->chars;
    ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobPath.status==='unreachable'&&jobPath.links.length===0").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("linkData.links[0].disabled=false;document.getElementById('routes').setAttribute('data',JSON.stringify(linkData));jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.links[0].id==='gap'").to_const()).asBool());
}
TEST_F(Scene3dTest, LinkedNavigationPendingJobsRejectChangedActionMetadata) {
    ASSERT_NE(load_page("test/scene3d/navigation-links.html"),nullptr);pump_js();ASSERT_TRUE(start_navigation_bake(false));
    ASSERT_FALSE(item_is_error(run_js("globalThis.oldLinkToken=jobToken;globalThis.linkData=JSON.parse(document.getElementById('routes').getAttribute('data'));linkData.links[0].cost=0;document.getElementById('routes').setAttribute('data',JSON.stringify(linkData));jobRequest('publish',oldLinkToken)")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobState.status==='stale'&&jobState.generation===null").to_const()).asBool());
    ASSERT_TRUE(start_navigation_bake());ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.links[0].cost===0&&jobPath.cost===0").to_const()).asBool());
}
TEST_F(Scene3dTest, TypedNavigationLinksRetainGeometryAcrossTemplateAndLinkOnlyEdits) {
    ASSERT_NE(load_page("test/scene3d/navigation-jobs-rerender.ls"),nullptr);pump_js();ASSERT_TRUE(start_navigation_bake(false));
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('redraw').click()")));pump_js();
    ASSERT_FALSE(item_is_error(run_js("jobRequest('publish',jobToken)")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.links.length===1&&jobPath.links[0].id==='warp'&&jobPath.cost===0").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.typedLinkPath=jobPath;document.getElementById('redraw').click()")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.generation===typedLinkPath.generation&&jobPath.links[0].id==='warp'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('toggle').click()")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobCache.assets[0].ready&&jobCache.assets[0].generation>typedLinkPath.generation").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();EXPECT_TRUE(ItemReader(run_js("jobPath.status==='complete'&&jobPath.links.length===0&&jobPath.cost>0&&jobPath.source_hash===typedLinkPath.source_hash").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("document.getElementById('toggle').click()")));pump_js();ASSERT_FALSE(item_is_error(run_js("jobRequest('path')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("jobPath.links.length===1&&jobPath.cost===0&&jobPath.source_hash===typedLinkPath.source_hash").to_const()).asBool());
}

// native command results and event admission require an explicit evaluator owner.
class Scene3dAgentTest : public Scene3dTest {
  protected:
    ItemReader cue_field(const ArrayReader& events, int64_t index, const char* name) {
        // runtime snapshots contain VMaps; the ordinary Mark map reader accepts authored data maps only.
        return ItemReader(item_attr(events.get(index).item(), name).to_const());
    }
    DomElement* cue_marker(DomElement* clip, const char* name, const char* time) {
        auto* marker = element("animation-marker", clip);
        attr(marker, "name", name);
        attr(marker, "time", time);
        return marker;
    }
    Item animation_batch(const char* commands, uint64_t sequence, uint64_t tick, Item envelope = ItemNull) {
        RootFrame roots(1);
        Rooted<Item> source(roots, envelope);
        if (ItemReader(source.get().to_const()).isNull()) {
            source.set(agent_command(R"({"operation":"animation_read"})"));
        }
        struct InputOwner {
            Pool* pool = pool_create();
            ~InputOwner() {
                pool_destroy(pool);
            }
        } input;
        auto* parsed = Input::create(input.pool);
        bool valid = false;
        Item values = parse_json_to_item_strict(parsed, commands, &valid);
        EXPECT_TRUE(valid);
        RootedValueBuilder batch(RootedValueBuilder::DATA_MAP), request(RootedValueBuilder::DATA_MAP);
        const char* fields[] = {"session", "generation", "service_generation", "revision", "world_identity"};
        for (const char* key : fields) {
            batch.put(key, item_attr(source.get(), key));
        }
        batch.put("sequence", box_uint64_value(sequence));
        batch.put("tick", box_uint64_value(tick));
        batch.put("commands", values);
        request.put("operation", Item{.item = s2it(heap_create_name("animation_commands"))});
        request.put("batch", batch.value.get());
        return valid ? scene3d_control(root, request.value.get()) : ItemError;
    }
    Item animation_command(const char* clip, const char* fields, uint64_t sequence, uint64_t tick,
                           Item envelope = ItemNull) {
        auto* state = scene3d_prepare_animations(root);
        auto* action = scene3d_animation_action(state, clip);
        EXPECT_NE(action, nullptr);
        if (!action) {
            return ItemError;
        }
        char commands[2048];
        snprintf(commands, sizeof(commands), "[{\"clip\":\"%s\",\"identity\":\"%llu\",%s}]", clip,
                 (unsigned long long)action->identity, fields);
        return animation_batch(commands, sequence, tick, envelope);
    }
    Runtime runtime={};
    Pool* source_pool=nullptr;
    void SetUp() override {
        Scene3dTest::SetUp();source_pool=pool_create();ASSERT_NE(source_pool,nullptr);
        doc.input=Input::create(source_pool);ASSERT_NE(doc.input,nullptr);runtime_init(&runtime);
        ASSERT_FALSE(item_is_error(transpile_js_to_mir(&runtime,"0;","agent-bootstrap.js",nullptr)));
        ASSERT_TRUE(radiant_bind_document_script_host(&ui,&doc));
    }
    void TearDown() override {
        // pending notifications must close while their document and node registry still exist.
        js_event_loop_cancel_document_timers(&doc);
        dom_set_document(nullptr);
        Scene3dTest::TearDown();
        runtime_cleanup(&runtime);
        pool_destroy(source_pool);
    }
};

TEST_F(Scene3dAgentTest, AudioReadExposesSceneOwnedNativeStateBeforeAnyClipPlays) {
    RootedValueBuilder request(RootedValueBuilder::DATA_MAP);
    request.put("operation", Item{.item=s2it(heap_create_name("audio_read"))});
    RootFrame roots(1); Rooted<Item> result(roots, scene3d_control(root, request.value.get()));
    ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_EQ(get_type_id(result.get()), LMD_TYPE_VMAP);
    EXPECT_EQ(ItemReader(item_attr(result.get(), "sources").to_const()).asArray().length(), 0);
}

TEST_F(Scene3dAgentTest, PhysicsCommandCanAcknowledgeWithoutSnapshot) {
    runtime_stage(false);
    ASSERT_NE(snapshot(), nullptr);
    MarkBuilder builder(doc.input);
    Item wake = builder.map().put("type", "wake").put("body", "moving").final();
    Item batch = builder.array().append(wake).final();
    auto apply = [&](Item request) { return scene3d_physics_control(root, request); };
    Item full = apply(builder.map().put("operation", "apply").put("commands", batch).final());
    ASSERT_TRUE(ItemReader(item_attr(full, "bodies").to_const()).isArray());
    Item receipt = apply(builder.map().put("operation", "apply").put("commands", batch).put("snapshot", false).final());
    EXPECT_EQ(receipt.item, b2it(true));
    EXPECT_TRUE(item_is_error(apply(builder.map().put("operation", "apply").put("commands", batch).put("snapshot", "no").final())));
    EXPECT_TRUE(item_is_error(apply(builder.map().put("operation", "apply").put("commands", wake).put("snapshot", false).final())));
}

class Scene3dAudioTest : public Scene3dAgentTest {
    bool previous_offline;
    AudioFixtureSpeechEngine speech_engine;
protected:
    struct ReaderReservations {
        DomDocument* document;
        uint64_t ids[AUDIO_SCENE_READERS] = {};
        size_t count = 0;

        bool fill_to(size_t target) {
            size_t players, bytes;
            if (!radiant_audio_usage(document, &players, &bytes) || players > target || target > AUDIO_SCENE_READERS)
                return false;
            for (; players < target; players++) {
                // reserve reader slots while leaving PCM capacity for the fixture.
                uint64_t id = radiant_audio_storage_acquire(document, 1);
                if (!id) return false;
                ids[count++] = id;
            }
            return true;
        }
        void release() {
            while (count) radiant_audio_storage_release(document, ids[--count]);
        }
        ~ReaderReservations() { release(); }
    };

    struct NetworkOrigin {
        DomDocument* document; Url* local; Url* network;
        explicit NetworkOrigin(DomDocument* doc) : document(doc), local(doc->url), network(url_parse("https://example.test/scene")) {
            if (network) doc->url = lam::own(network);
        }
        ~NetworkOrigin() { radiant_audio_grant_activation(false); document->url = lam::own(local); url_destroy(network); }
    };
    void SetUp() override {
        Scene3dAgentTest::SetUp(); previous_offline = audio_bus_offline(); audio_bus_set_offline(true);
        attr(camera, "position", "0 0 0"); attr(camera, "target", "0 0 -1");
    }
    void TearDown() override { Scene3dAgentTest::TearDown(); audio_bus_set_offline(previous_offline); }
    void use_device_output() {
        // test the device-bound mixer with a hidden window and the bus kept offline.
        ui.headless = false;
    }
    void fake_speech() { ASSERT_TRUE(speech_engine.use_fake()); }
    DomElement* speaker(const char* id = "speaker", DomElement* parent = nullptr) {
        auto* source = element("audio-source", parent ? parent : root);
        attr(source, "id", id); attr(source, "clip", "tone"); attr(source, "position", "1 0 0");
        attr(source, "loop", "true"); attr(source, "smoothing", "0"); return source;
    }
    Item read_audio() { return agent_command(R"({"operation":"audio_read"})"); }
    struct AudioRow {
        Item value;
        ItemReader get(const char* key) const { return ItemReader(item_attr(value, key).to_const()); }
    };
    AudioRow source_row(Item packet, unsigned index = 0) { return {ItemReader(item_attr(packet, "sources").to_const()).asArray().get(index).item()}; }
    Item call_audio(const char* operation, Item payload) {
        RootedValueBuilder request(RootedValueBuilder::DATA_MAP); request.put("payload", payload);
        request.put("operation", Item{.item=s2it(heap_create_name(operation))});
        return scene3d_control(root, request.value.get());
    }
    void ticket(RootedValueBuilder* payload, uint64_t session = 0) {
        Scene3dRuntimeStats clock = {}; scene3d_runtime_stats(scene3d_runtime(root), &clock);
        payload->put("session", box_uint64_value(session ? session : clock.session));
    }
    enum class UploadMode { Snapshot, Receipt, Malformed };
    Item upload(uint64_t expected = 0, int16_t sample = 16384, const char* id = "tone",
                UploadMode mode = UploadMode::Snapshot) {
        if (!scene3d_prepare_animations(root)) return ItemError;
        unsigned char bytes[44 + 256 * 4]; size_t length = audio_fixture_wave(bytes, sizeof(bytes), AUDIO_BUS_RATE, 2, 256, sample, sample);
        RootedValueBuilder payload(RootedValueBuilder::DATA_MAP); ticket(&payload);
        payload.put("id", Item{.item=s2it(heap_create_name(id))}); payload.put("expected", box_uint64_value(expected));
        if (mode == UploadMode::Receipt) payload.put("snapshot", Item{.item=ITEM_FALSE});
        payload.put("bytes", Item{.item=x2it(heap_binary_from_bytes((const char*)bytes, mode == UploadMode::Malformed ? 12 : length))});
        Item result = call_audio("audio_clip", payload.value.get()); memset(bytes, 0, sizeof(bytes)); return result;
    }
    Item transport(const char* action, const char* id = "speaker", uint64_t identity = 0, uint64_t session = 0) {
        RootFrame roots(1); Rooted<Item> packet(roots, read_audio());
        if (!identity && !item_is_error(packet.get())) {
            auto rows = ItemReader(item_attr(packet.get(), "sources").to_const()).asArray();
            for (int64_t i = 0; i < rows.length(); i++) if (!strcmp(AudioRow{rows.get(i).item()}.get("id").asString()->chars, id))
                scene3d_counter(AudioRow{rows.get(i).item()}.get("identity"), &identity);
        }
        RootedValueBuilder payload(RootedValueBuilder::DATA_MAP); ticket(&payload, session);
        payload.put("source", Item{.item=s2it(heap_create_name(id))}); payload.put("identity", box_uint64_value(identity));
        payload.put("action", Item{.item=s2it(heap_create_name(action))}); return call_audio("audio_command", payload.value.get());
    }
    void pcm(float left, float right, unsigned frames = 8) {
        float samples[64 * 2]; ASSERT_LE(frames, 64u);
        ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), samples, frames));
        for (unsigned i = 0; i < frames; i++) { EXPECT_NEAR(samples[i * 2], left, 2e-6); EXPECT_NEAR(samples[i * 2 + 1], right, 2e-6); }
    }
    Item cue(Item packet, const char* op, uint64_t frame, unsigned index = 0, const char* late = nullptr,
             double seconds = -1, uint64_t identity = 0, uint64_t clip = 0) {
        RootedValueBuilder event(RootedValueBuilder::DATA_MAP); auto row = source_row(packet, index);
        event.put("source", row.get("id").item()); event.put("identity", identity ? box_uint64_value(identity) : row.get("identity").item());
        event.put("op", Item{.item=s2it(heap_create_name(op))});
        if (!strcmp(op, "play")) {
            Item asset = ItemReader(item_attr(packet, "clips").to_const()).asArray().get(0).item();
            event.put("clip_identity", clip ? box_uint64_value(clip) : item_attr(asset, "identity"));
        }
        if (seconds >= 0) {
            event.put("clock", Item{.item=s2it(heap_create_name("scene"))}); event.put("seconds", push_d(seconds));
        } else event.put("frame", box_uint64_value(frame));
        if (late) event.put("late", Item{.item=s2it(heap_create_name(late))});
        return event.value.get();
    }
    Item schedule(Item events, uint64_t sequence = 1, uint64_t epoch = 1) {
        RootedValueBuilder payload(RootedValueBuilder::DATA_MAP); ticket(&payload);
        payload.put("epoch", box_uint64_value(epoch)); payload.put("sequence", box_uint64_value(sequence)); payload.put("events", events);
        return call_audio("audio_schedule", payload.value.get());
    }
    Item queue(Item packet, const char* op, uint64_t frame, uint64_t sequence = 1, uint64_t epoch = 1,
               const char* late = nullptr, double seconds = -1) {
        RootedValueBuilder events(true); events.append(cue(packet, op, frame, 0, late, seconds)); return schedule(events.value.get(), sequence, epoch);
    }
    AudioRow cue_row(Item packet, const char* key, unsigned index = 0) {
        return {ItemReader(item_attr(packet, key).to_const()).asArray().get(index).item()};
    }
    unsigned cue_count(Item packet, const char* key) { return (unsigned)ItemReader(item_attr(packet, key).to_const()).asArray().length(); }
    uint64_t bus_identity(Item packet, const char* name) {
        auto buses = ItemReader(item_attr(packet, "buses").to_const()).asArray();
        for (int64_t i = 0; i < buses.length(); i++) {
            auto row = AudioRow{buses.get(i).item()};
            if (!strcmp(row.get("id").asString()->chars, name)) return row.get("identity").asUInt64();
        }
        return 0;
    }
    Item provider_read(const char* provider, uint64_t token) {
        RootedValueBuilder request(RootedValueBuilder::DATA_MAP); ticket(&request);
        request.put("provider", Item{.item=s2it(heap_create_name(provider))}); request.put("token", box_uint64_value(token));
        return call_audio("audio_provider_read", request.value.get());
    }
    Item provider_route(const char* provider, uint64_t token, const char* bus, uint64_t identity, uint64_t expected = 0, uint64_t session = 0) {
        RootedValueBuilder request(RootedValueBuilder::DATA_MAP); ticket(&request, session);
        request.put("provider", Item{.item=s2it(heap_create_name(provider))}); request.put("token", box_uint64_value(token));
        request.put("bus", bus ? Item{.item=s2it(heap_create_name(bus))} : ItemNull); request.put("identity", box_uint64_value(identity));
        request.put("expected", box_uint64_value(expected)); return call_audio("audio_provider_route", request.value.get());
    }
    Item render_open(Item packet, uint64_t frames = 64, uint64_t start = 17) {
        RootedValueBuilder events(true), request(RootedValueBuilder::DATA_MAP); events.append(cue(packet, "play", start));
        ticket(&request); request.put("frames", box_uint64_value(frames)); request.put("events", events.value.get());
        return call_audio("audio_render_open", request.value.get());
    }
    Item render_provider_open(const char* kind, uint64_t token, uint64_t frames = 480,
        const char* bus = "master", double position = 0, Item events = ItemNull) {
        RootedValueBuilder provider(RootedValueBuilder::DATA_MAP), providers(true), request(RootedValueBuilder::DATA_MAP);
        provider.put("provider", Item{.item=s2it(heap_create_name(kind))}); provider.put("token", box_uint64_value(token));
        provider.put("bus", Item{.item=s2it(heap_create_name(bus))}); provider.put("position", push_d(position)); providers.append(provider.value.get());
        ticket(&request); request.put("frames", box_uint64_value(frames)); request.put("providers", providers.value.get());
        if (events.item != ItemNull.item) request.put("events", events);
        return call_audio("audio_render_open", request.value.get());
    }
    Item render_command(const char* operation, uint64_t id, uint64_t frames = 64, uint64_t offset = 0, const char* format = nullptr) {
        RootedValueBuilder request(RootedValueBuilder::DATA_MAP); ticket(&request); request.put("job", box_uint64_value(id));
        request.put("frames", box_uint64_value(frames)); request.put("offset", box_uint64_value(offset));
        if (format) request.put("format", Item{.item=s2it(heap_create_name(format))});
        return call_audio(operation, request.value.get());
    }
    uint64_t render_id(Item packet) { return ItemReader(item_attr(packet, "job").to_const()).asUInt64(); }
    float render_sample(Item packet, unsigned frame, unsigned channel = 1) {
        return audio_fixture_sample(binary_data(item_attr(packet, "data").get_binary()), frame, channel);
    }
};

class Scene3dCaptureTest : public Scene3dAudioTest {
protected:
    AudioFixtureCaptureBackend host;
    uint64_t token = 0;
    void acquire(bool pending = false) {
        auto backend = host.backend(); ASSERT_TRUE(radiant_capture_set_backend(&doc, &backend));
        ASSERT_TRUE(radiant_capture_grant(&doc, true)); if (pending) host.permission = AUDIO_CAPTURE_PENDING;
        token = radiant_capture_open(&doc); ASSERT_NE(token, 0u);
    }
    void input(uint64_t frame, unsigned count = 4) {
        ASSERT_NE(host.sink, nullptr); ASSERT_LE(count, 64u); float samples[128];
        for (unsigned i = 0; i < count; i++) { samples[i * 2] = .5f; samples[i * 2 + 1] = -.25f; }
        ASSERT_EQ(audio_capture_pcm_write(host.sink, frame, samples, count), count);
    }
};
TEST_F(Scene3dCaptureTest, NamedGainAndLiveRewirePreserveBothPcmReaders) {
    auto* first = element("audio-bus", root); attr(first, "id", "mic"); attr(first, "gain", ".25"); attr(first, "smoothing", "0");
    auto* second = element("audio-bus", root); attr(second, "id", "other"); attr(second, "gain", ".5"); attr(second, "smoothing", "0");
    RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    auto a = bus_identity(packet.get(), "mic"), b = bus_identity(packet.get(), "other"); ASSERT_NE(a, 0u); ASSERT_NE(b, 0u);
    acquire(); ASSERT_FALSE(item_is_error(provider_route("capture", token, "mic", a))); input(0);
    ASSERT_TRUE(radiant_capture_monitor(&doc, token, .5f)); input(4); pcm(.0625f, -.03125f, 4);
    input(8); ASSERT_FALSE(item_is_error(provider_route("capture", token, "other", b, a))); pcm(.125f, -.0625f, 4);
    float recorded[24]; uint64_t first_frame = UINT64_MAX;
    ASSERT_EQ(radiant_capture_read(&doc, token, recorded, 12, &first_frame), 12u); EXPECT_EQ(first_frame, 0u);
    for (unsigned i = 0; i < 12; i++) { EXPECT_FLOAT_EQ(recorded[i * 2], .5f); EXPECT_FLOAT_EQ(recorded[i * 2 + 1], -.25f); }
    attr(second, "mute", "true"); ASSERT_FALSE(item_is_error(read_audio())); input(12); pcm(0, 0, 4);
    ASSERT_TRUE(radiant_capture_monitor(&doc, token, 0)); input(16);
    ASSERT_FALSE(item_is_error(provider_route("capture", token, "mic", a, b))); input(20);
    ASSERT_EQ(radiant_capture_read(&doc, token, recorded, 12, &first_frame), 12u); EXPECT_EQ(first_frame, 12u);
    result.set(provider_read("capture", token)); ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_EQ(ItemReader(item_attr(result.get(), "route").to_const()).asUInt64(), a);
    EXPECT_DOUBLE_EQ(ItemReader(item_attr(result.get(), "position").to_const()).asFloat(), 24.0 / AUDIO_BUS_RATE);
    EXPECT_FLOAT_EQ(ItemReader(item_attr(result.get(), "gain").to_const()).asFloat(), 0);
}
TEST_F(Scene3dCaptureTest, NamedDelayProcessesOnlyMonitoringAndLeavesRecordedPcmUnchanged) {
    auto* bus = element("audio-bus", root); attr(bus, "id", "mic"); attr(bus, "gain", ".5"); attr(bus, "smoothing", "0");
    auto* effect = element("audio-effect", bus); attr(effect, "type", "delay"); attr(effect, "seconds", ".001"); attr(effect, "wet", "1"); attr(effect, "feedback", "0");
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); auto route = bus_identity(packet.get(), "mic");
    acquire(); ASSERT_FALSE(item_is_error(provider_route("capture", token, "mic", route))); ASSERT_TRUE(radiant_capture_monitor(&doc, token, 1));
    const float impulse[] = {.5f,-.25f,0,0,0,0,0,0}; ASSERT_EQ(audio_capture_pcm_write(host.sink, 0, impulse, 4), 4u);
    float output[128]; ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), output, 64));
    for (unsigned i = 0; i < 64; i++) { EXPECT_FLOAT_EQ(output[i * 2], i == 48 ? .25f : 0); EXPECT_FLOAT_EQ(output[i * 2 + 1], i == 48 ? -.125f : 0); }
    float recorded[8]; uint64_t first = 0; ASSERT_EQ(radiant_capture_read(&doc, token, recorded, 4, &first), 4u);
    EXPECT_EQ(memcmp(recorded, impulse, sizeof(impulse)), 0);
}
TEST_F(Scene3dCaptureTest, RetainedCaptureRoutesFenceBusRemovalAndStopReleasesTheReference) {
    auto* bus = element("audio-bus", root); attr(bus, "id", "mic");
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); auto route = bus_identity(packet.get(), "mic");
    acquire(); ASSERT_FALSE(item_is_error(provider_route("capture", token, "mic", route)));
    EXPECT_TRUE(item_is_error(provider_route("capture", token, "mic", route, 1)));
    EXPECT_TRUE(item_is_error(provider_route("capture", token, "mic", route + 1, route)));
    auto session = ItemReader(item_attr(packet.get(), "session").to_const()).asUInt64();
    EXPECT_TRUE(item_is_error(provider_route("capture", token, nullptr, 0, route, session + 1)));
    ASSERT_TRUE(root->remove_child(bus)); doc.advance_mutation_epoch(); EXPECT_TRUE(item_is_error(read_audio()));
    ASSERT_TRUE(radiant_capture_stop(&doc, token)); EXPECT_FALSE(item_is_error(read_audio()));
    EXPECT_TRUE(item_is_error(provider_route("capture", token, "master", bus_identity(packet.get(), "master"))));
    EXPECT_EQ(host.closes, 1u);
}
TEST_F(Scene3dCaptureTest, PendingDenialAndRevocationReleaseNamedReferencesWithoutImplicitAcquisition) {
    auto* bus = element("audio-bus", root); attr(bus, "id", "mic");
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); auto route = bus_identity(packet.get(), "mic");
    acquire(true); ASSERT_FALSE(item_is_error(provider_route("capture", token, "mic", route))); EXPECT_EQ(host.opens, 0u);
    host.permission = AUDIO_CAPTURE_DENIED; AudioProviderInfo info;
    ASSERT_TRUE(radiant_capture_routing(&doc, token, &info)); EXPECT_STREQ(info.state, "denied"); EXPECT_EQ(info.route, 0u);
    ASSERT_TRUE(root->remove_child(bus)); doc.advance_mutation_epoch(); EXPECT_FALSE(item_is_error(read_audio()));
    EXPECT_EQ(host.opens, 0u); host.permission = AUDIO_CAPTURE_ALLOWED; token = radiant_capture_open(&doc); ASSERT_NE(token, 0u);
    packet.set(read_audio()); route = bus_identity(packet.get(), "master"); ASSERT_FALSE(item_is_error(provider_route("capture", token, "master", route)));
    ASSERT_TRUE(radiant_capture_monitor(&doc, token, 1)); input(0); ASSERT_TRUE(radiant_capture_grant(&doc, false));
    ASSERT_TRUE(radiant_capture_routing(&doc, token, &info)); EXPECT_STREQ(info.state, "revoked"); EXPECT_EQ(info.route, 0u);
    EXPECT_EQ(host.closes, 1u); EXPECT_EQ(host.closed_frame, 4u); EXPECT_EQ(host.sink, nullptr);
    ASSERT_TRUE(radiant_capture_grant(&doc, true)); token = radiant_capture_open(&doc); ASSERT_NE(token, 0u);
    ASSERT_FALSE(item_is_error(provider_route("capture", token, "master", route))); host.loss = true;
    ASSERT_TRUE(radiant_capture_routing(&doc, token, &info)); EXPECT_STREQ(info.state, "lost"); EXPECT_EQ(info.route, 0u); EXPECT_EQ(host.closes, 2u);
}
TEST_F(Scene3dCaptureTest, GraphLossStopsMonitoringWhileRecordingContinuesAndExplicitDetachmentRecovers) {
    auto* shell = element("div"); ASSERT_TRUE(shell->append_child(root)); doc.root = lam::up(shell); doc.advance_mutation_epoch();
    auto* bus = element("audio-bus", root); attr(bus, "id", "mic");
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); auto route = bus_identity(packet.get(), "mic");
    acquire(); ASSERT_FALSE(item_is_error(provider_route("capture", token, "mic", route))); ASSERT_TRUE(radiant_capture_monitor(&doc, token, 1)); input(0);
    ASSERT_TRUE(shell->remove_child(root)); doc.advance_mutation_epoch(); radiant_audio_tick(&doc, 0);
    AudioProviderInfo info; ASSERT_TRUE(radiant_capture_routing(&doc, token, &info));
    EXPECT_STREQ(info.state, "capturing"); EXPECT_EQ(info.loss, AUDIO_VOICE_ROUTE_LOST); EXPECT_FALSE(info.route_valid); EXPECT_EQ(info.gain, 0);
    EXPECT_FALSE(radiant_capture_monitor(&doc, token, 1)); EXPECT_EQ(host.closes, 0u); input(4);
    float recorded[16]; uint64_t first = UINT64_MAX; ASSERT_EQ(radiant_capture_read(&doc, token, recorded, 8, &first), 8u); EXPECT_EQ(first, 0u);
    const char* error = nullptr; ASSERT_TRUE(radiant_capture_route(&doc, token, route, 0, &error)) << error;
    ASSERT_TRUE(radiant_capture_monitor(&doc, token, .5f)); input(8); pcm(.25f, -.125f, 4);
}
TEST_F(Scene3dCaptureTest, UnactivatedNetworkInputCanRouteButCannotMonitorRewireOrUnmuteAudibleInput) {
    auto* bus = element("audio-bus", root); attr(bus, "id", "mic"); attr(bus, "mute", "true"); attr(bus, "smoothing", "0");
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); auto route = bus_identity(packet.get(), "mic");
    NetworkOrigin origin(&doc); ASSERT_NE(origin.network, nullptr); acquire();
    ASSERT_FALSE(item_is_error(provider_route("capture", token, "mic", route))); EXPECT_FALSE(radiant_capture_monitor(&doc, token, 1));
    radiant_audio_grant_activation(true); ASSERT_TRUE(radiant_capture_monitor(&doc, token, 1)); input(0); pcm(0, 0, 4);
    radiant_audio_grant_activation(false); EXPECT_FALSE(radiant_document_may_start_audio(&doc));
    EXPECT_TRUE(item_is_error(provider_route("capture", token, nullptr, 0, route)));
    attr(bus, "mute", "false"); EXPECT_TRUE(item_is_error(read_audio()));
    ASSERT_TRUE(radiant_capture_monitor(&doc, token, 0)); EXPECT_FALSE(item_is_error(read_audio()));
    ASSERT_FALSE(item_is_error(provider_route("capture", token, nullptr, 0, route))); EXPECT_FALSE(radiant_capture_monitor(&doc, token, .5f));
    radiant_audio_note_activation(&doc); ASSERT_TRUE(radiant_capture_monitor(&doc, token, .5f)); input(4); pcm(.25f, -.125f, 4);
}
TEST_F(Scene3dCaptureTest, OutputLossRetainsTheNamedBindingAndInputWhileReenableRestoresTheBus) {
    use_device_output();
    auto* bus = element("audio-bus", root); attr(bus, "id", "mic"); attr(bus, "gain", ".25"); attr(bus, "smoothing", "0");
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); auto route = bus_identity(packet.get(), "mic"); acquire();
    ASSERT_FALSE(item_is_error(provider_route("capture", token, "mic", route))); ASSERT_TRUE(radiant_capture_monitor(&doc, token, .5f)); input(0);
    audio_bus_retire_output(); AudioProviderInfo info; ASSERT_TRUE(radiant_capture_routing(&doc, token, &info));
    EXPECT_STREQ(info.state, "capturing"); EXPECT_EQ(info.route, route); EXPECT_TRUE(info.route_valid); EXPECT_EQ(info.loss, AUDIO_VOICE_DEVICE_LOST);
    EXPECT_EQ(host.closes, 0u); input(4); float recorded[16]; uint64_t first = 0; EXPECT_EQ(radiant_capture_read(&doc, token, recorded, 8, &first), 8u);
    ASSERT_TRUE(radiant_capture_monitor(&doc, token, .5f)); input(8); pcm(.0625f, -.03125f, 4);
    ASSERT_TRUE(radiant_capture_routing(&doc, token, &info)); EXPECT_EQ(info.loss, AUDIO_VOICE_OK);
}
TEST_F(Scene3dCaptureTest, ForeignAndFullRouteTablesRejectAtomicallyAndLiveExportNeverConsumesInput) {
    auto* bus = element("audio-bus", root); attr(bus, "id", "mic"); RootFrame roots(1); Rooted<Item> packet(roots, read_audio());
    auto route = bus_identity(packet.get(), "mic"); acquire(); auto mix = radiant_document_submix(&doc); AudioRouteRef references[AUDIO_ROUTE_REFERENCES] = {};
    for (auto& ref : references) ASSERT_TRUE(audio_submix_bind_route(mix, &ref, 0, route));
    EXPECT_TRUE(item_is_error(provider_route("capture", token, "mic", route))); AudioProviderInfo info;
    ASSERT_TRUE(radiant_capture_routing(&doc, token, &info)); EXPECT_EQ(info.route, 0u);
    audio_submix_release_route(mix, references[0]); references[0] = 0; ASSERT_FALSE(item_is_error(provider_route("capture", token, "mic", route)));
    AudioSubmixId foreign = audio_submix_create(); ASSERT_NE(foreign, 0u); auto graph = audio_submix_graph_open(foreign);
    AudioGraphConfig config = {}; config.count = 1; config.buses[0] = audio_graph_bus_default("master"); ASSERT_TRUE(audio_fixture_graph_publish(foreign, graph, config));
    auto other = audio_submix_graph_route(foreign, graph, nullptr, "master"); const char* error = nullptr;
    EXPECT_FALSE(radiant_capture_route(&doc, token, route, other, &error)); audio_submix_destroy(foreign);
    size_t players = 0, bytes = 0, after = 0; ASSERT_TRUE(radiant_audio_usage(&doc, &players, &bytes)); input(0);
    EXPECT_TRUE(item_is_error(render_provider_open("capture", token, 64)));
    ASSERT_TRUE(radiant_audio_usage(&doc, &players, &after)); EXPECT_EQ(after, bytes); EXPECT_EQ(players, 1u);
    float recorded[8]; uint64_t first = 0; EXPECT_EQ(radiant_capture_read(&doc, token, recorded, 4, &first), 4u);
    ASSERT_TRUE(radiant_capture_routing(&doc, token, &info)); EXPECT_EQ(info.route, route); EXPECT_EQ(host.closes, 0u);
    for (auto ref : references) audio_submix_release_route(mix, ref);
    struct Peer { DomDocument* doc; ~Peer() { dom_document_destroy(doc); } } peer{dom_document_create(doc.input)};
    ASSERT_NE(peer.doc, nullptr); dom_document_borrow_input_resources(peer.doc);
    const auto* provider = radiant_audio_provider("capture"); ASSERT_NE(provider, nullptr);
    EXPECT_FALSE(provider->read(peer.doc, token, &info)); EXPECT_FALSE(provider->route(peer.doc, token, 0, route, &error));
    auto old = token; ASSERT_TRUE(radiant_capture_stop(&doc, token)); token = radiant_capture_open(&doc); ASSERT_NE(token, 0u); EXPECT_NE(token, old);
    EXPECT_TRUE(item_is_error(provider_read("capture", old))); EXPECT_TRUE(item_is_error(provider_route("capture", old, "mic", route)));
}
TEST_F(Scene3dCaptureTest, ImportedProceduralRoutesPreserveExactTicketsAndCopiedPcm) {
    ASSERT_NE(load_page("test/scene3d/capture-routes.html"), nullptr); pump_js(); ASSERT_NE(page, nullptr);
    auto backend = host.backend(); ASSERT_TRUE(radiant_capture_set_backend(page, &backend)); ASSERT_TRUE(radiant_capture_grant(page, true));
    ASSERT_FALSE(item_is_error(run_js("captureRouteCall('open')"))); pump_js();
    EXPECT_TRUE(ItemReader(run_js("!captureBusy&&capturePacket.state==='capturing'&&typeof captureToken==='bigint'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("captureRouteCall('route')"))); pump_js();
    EXPECT_TRUE(ItemReader(run_js("!captureBusy&&captureProvider.provider==='capture'&&captureProvider.token===captureToken&&captureProvider.route>0n&&captureProvider.route_valid&&captureProvider.gain===0").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("captureRouteCall('monitor')"))); pump_js();
    EXPECT_TRUE(ItemReader(run_js("!captureBusy&&capturePacket.monitor_gain===0.5").to_const()).asBool());
    input(0); // the injected backend belongs to the loaded document, not the fixture's synthetic scene.
    ASSERT_FALSE(item_is_error(run_js("captureRouteCall('route','other')"))); pump_js();
    float output[8]; ASSERT_TRUE(audio_submix_render(radiant_document_submix(page), output, 4));
    for (unsigned i = 0; i < 4; i++) { EXPECT_FLOAT_EQ(output[i * 2], .125f); EXPECT_FLOAT_EQ(output[i * 2 + 1], -.0625f); }
    ASSERT_FALSE(item_is_error(run_js("captureRouteCall('read')"))); pump_js();
    EXPECT_TRUE(ItemReader(run_js("!captureBusy&&capturePacket.frames===4&&capturePacket.first_frame===0n&&capturePacket.next_frame===4n&&new Uint8Array(capturePacket.data).length===32").to_const()).asBool());
    EXPECT_TRUE(ItemReader(run_js("new DataView(new Uint8Array(capturePacket.data).buffer).getFloat32(0,true)===0.5").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("captureRouteCall('export')"))); pump_js();
    EXPECT_TRUE(ItemReader(run_js("!captureBusy&&captureExportRejected").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("captureRouteCall('stop')"))); pump_js();
    EXPECT_TRUE(ItemReader(run_js("!captureBusy&&capturePacket.state==='stopped'").to_const()).asBool());
    EXPECT_EQ(host.closes, 1u); EXPECT_EQ(host.closed_frame, 4u);
}

TEST_F(Scene3dAudioTest, SpatialAndStereoSourcesProduceKnownIndependentPcm) {
    auto* source = speaker(); ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play")));
    pcm(0, .5f);
    attr(source, "position", "0 0 -2"); ASSERT_FALSE(item_is_error(read_audio())); pcm(.25f * sqrtf(.5f), .25f * sqrtf(.5f));
    attr(source, "spatial", "none"); ASSERT_FALSE(item_is_error(read_audio())); pcm(.5f, .5f);
    attr(source, "spatial", "2d"); attr(source, "position", "-1 0 100"); ASSERT_FALSE(item_is_error(read_audio())); pcm(.5f, 0);
    auto* peer = speaker("peer"); attr(peer, "position", "1 0 0"); ASSERT_FALSE(item_is_error(transport("play", "peer")));
    pcm(.5f, .5f); ASSERT_FALSE(item_is_error(transport("pause", "peer"))); pcm(.5f, 0);
}
TEST_F(Scene3dAudioTest, NamedBusGainControlsSourcePcmUnderTheDocumentSubmix) {
    auto* source = speaker(); attr(source, "bus", "effects");
    auto* bus = element("audio-bus", root); attr(bus, "id", "effects"); attr(bus, "gain", ".25"); attr(bus, "smoothing", "0");
    ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play"))); pcm(0, .125f);
}
TEST_F(Scene3dAudioTest, MidiProvidersJoinNamedBusesWithoutBypassingTheirMuteThroughLegacyReverb) {
    auto* bus = element("audio-bus", root); attr(bus, "id", "music"); attr(bus, "mute", "true"); attr(bus, "smoothing", "0");
    RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull); ASSERT_FALSE(item_is_error(packet.get()));
    uint64_t token = audio_fixture_midi(root, .2); ASSERT_NE(token, 0u);
    RootedValueBuilder request(RootedValueBuilder::DATA_MAP); ticket(&request); request.put("provider", Item{.item=s2it(heap_create_name("midi"))});
    request.put("token", box_uint64_value(token)); request.put("expected", box_uint64_value(0)); request.put("bus", Item{.item=s2it(heap_create_name("music"))});
    request.put("identity", cue_row(packet.get(), "buses", 1).get("identity").item());
    result.set(call_audio("audio_provider_route", request.value.get())); ASSERT_FALSE(item_is_error(result.get()));
    ASSERT_TRUE(radiant_midi_command(&doc, token, "play", 0)); float output[4096 * 2];
    ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), output, 4096)); for (float sample : output) EXPECT_FLOAT_EQ(sample, 0);
}
TEST_F(Scene3dAudioTest, MidiNamedGainAndLiveRewiringMatchAnIndependentDefaultTransport) {
    auto* first = element("audio-bus", root); attr(first, "id", "music"); attr(first, "gain", ".25"); attr(first, "smoothing", "0");
    auto* second = element("audio-bus", root); attr(second, "id", "other"); attr(second, "gain", ".5"); attr(second, "smoothing", "0");
    RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull); ASSERT_FALSE(item_is_error(packet.get()));
    uint64_t music = bus_identity(packet.get(), "music"), other = bus_identity(packet.get(), "other");
    uint64_t reference = audio_fixture_midi(root, .2), target = audio_fixture_midi(root, .2); ASSERT_NE(reference, 0u); ASSERT_NE(target, 0u);
    ASSERT_TRUE(radiant_midi_command(&doc, reference, "reverb", 0)); ASSERT_TRUE(radiant_midi_command(&doc, target, "reverb", 0));
    ASSERT_TRUE(radiant_midi_command(&doc, reference, "play", 0)); float control[1024 * 2], output[512 * 2];
    auto mix = radiant_document_submix(&doc); ASSERT_TRUE(audio_submix_render(mix, control, 1024)); ASSERT_TRUE(radiant_midi_command(&doc, reference, "pause", 0));
    ASSERT_FALSE(item_is_error(provider_route("midi", target, "music", music))); ASSERT_TRUE(radiant_midi_command(&doc, target, "play", 0));
    ASSERT_TRUE(audio_submix_render(mix, output, 512)); double energy = 0;
    for (unsigned i = 0; i < 1024; i++) { EXPECT_NEAR(output[i], control[i] * .25f, 1e-6); energy += output[i] * output[i]; } EXPECT_GT(energy, 1e-8);
    MidiSnapshot before, after; ASSERT_TRUE(radiant_midi_info(&doc, target, &before));
    ASSERT_FALSE(item_is_error(provider_route("midi", target, "other", other, music))); ASSERT_TRUE(radiant_midi_info(&doc, target, &after));
    EXPECT_DOUBLE_EQ(before.position, after.position); ASSERT_TRUE(audio_submix_render(mix, output, 512));
    for (unsigned i = 0; i < 1024; i++) EXPECT_NEAR(output[i], control[1024 + i] * .5f, 1e-6);
    ASSERT_TRUE(radiant_midi_command(&doc, target, "pause", 0)); result.set(provider_read("midi", target)); ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_EQ(ItemReader(item_attr(result.get(), "route").to_const()).asUInt64(), other);
    ASSERT_FALSE(item_is_error(provider_route("midi", target, nullptr, 0, other))); ASSERT_TRUE(radiant_midi_command(&doc, target, "stop", 0));
    ASSERT_TRUE(radiant_midi_command(&doc, target, "play", 0)); ASSERT_TRUE(audio_submix_render(mix, output, 512));
    for (unsigned i = 0; i < 1024; i++) EXPECT_NEAR(output[i], control[i], 1e-6);
}
TEST_F(Scene3dAudioTest, PausedProviderReferencesRejectBusRemovalBeforeLiveSourceParametersChange) {
    auto* source = speaker(); auto* bus = element("audio-bus", root); attr(bus, "id", "music"); attr(bus, "smoothing", "0");
    ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play"))); RootFrame roots(2);
    Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull); uint64_t route = bus_identity(packet.get(), "music"), token = audio_fixture_midi(root, .2); ASSERT_NE(token, 0u);
    ASSERT_FALSE(item_is_error(provider_route("midi", token, "music", route))); attr(source, "gain", ".25"); ASSERT_TRUE(root->remove_child(bus)); doc.advance_mutation_epoch();
    EXPECT_TRUE(item_is_error(read_audio())); pcm(0, .5f); ASSERT_FALSE(item_is_error(provider_route("midi", token, nullptr, 0, route)));
    result.set(read_audio()); ASSERT_FALSE(item_is_error(result.get())); pcm(0, .125f); EXPECT_EQ(bus_identity(result.get(), "music"), 0u);
    EXPECT_TRUE(item_is_error(provider_route("midi", token, "master", route)));
}
TEST_F(Scene3dAudioTest, ProviderTicketsRejectStaleKindsSourcesRoutesSessionsAndExpectedValues) {
    auto* bus = element("audio-bus", root); attr(bus, "id", "music"); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    uint64_t route = bus_identity(packet.get(), "music"), token = audio_fixture_midi(root); ASSERT_NE(token, 0u);
    EXPECT_TRUE(item_is_error(provider_route("other", token, "music", route))); EXPECT_TRUE(item_is_error(provider_route("midi", UINT64_MAX, "music", route)));
    EXPECT_TRUE(item_is_error(provider_route("midi", token, "music", route + 1))); EXPECT_TRUE(item_is_error(provider_route("midi", token, "music", route, 1)));
    uint64_t session = ItemReader(item_attr(packet.get(), "session").to_const()).asUInt64(); EXPECT_TRUE(item_is_error(provider_route("midi", token, "music", route, 0, session + 1)));
    ASSERT_FALSE(item_is_error(provider_route("midi", token, "music", route))); EXPECT_TRUE(item_is_error(provider_route("midi", token, nullptr, 0, 0)));
    result.set(provider_read("midi", token)); ASSERT_FALSE(item_is_error(result.get())); EXPECT_EQ(ItemReader(item_attr(result.get(), "route").to_const()).asUInt64(), route);
}
TEST_F(Scene3dAudioTest, SpeechPendingRoutesPauseAndLiveRewiringMatchIndependentPcm) {
    fake_speech(); auto* bus = element("audio-bus", root); attr(bus, "id", "speech"); attr(bus, "gain", ".25"); attr(bus, "smoothing", "0");
    auto* other_bus = element("audio-bus", root); attr(other_bus, "id", "other"); attr(other_bus, "gain", ".5"); attr(other_bus, "smoothing", "0");
    RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull); auto route = bus_identity(packet.get(), "speech"), other = bus_identity(packet.get(), "other");
    auto reference = audio_fixture_speech(root); ASSERT_NE(reference, 0u); ASSERT_TRUE(radiant_speech_tick(&doc)); auto mix = radiant_document_submix(&doc);
    float control[2048 * 2], first[512 * 2], second[512 * 2]; ASSERT_TRUE(audio_submix_render(mix, control, 2048));
    ASSERT_TRUE(radiant_speech_command(&doc, reference, "cancel")); EXPECT_FALSE(radiant_speech_tick(&doc));
    auto target = audio_fixture_speech(root, "go", 1, radiant_audio_clock(&doc) + .01); ASSERT_NE(target, 0u);
    ASSERT_FALSE(item_is_error(provider_route("speech", target, "speech", route))); ASSERT_TRUE(radiant_speech_tick(&doc));
    ASSERT_TRUE(audio_submix_render(mix, first, 512)); for (unsigned i = 0; i < 512; i++) for (unsigned channel = 0; channel < 2; channel++)
        EXPECT_NEAR(first[i * 2 + channel], i < 480 ? 0 : control[(i - 480) * 2 + channel] * .25f, 1e-6);
    ASSERT_TRUE(radiant_speech_tick(&doc)); ASSERT_TRUE(radiant_speech_command(&doc, target, "pause")); SpeechInfo before, after;
    ASSERT_TRUE(radiant_speech_info(&doc, target, &before)); ASSERT_FALSE(item_is_error(provider_route("speech", target, "other", other, route)));
    ASSERT_TRUE(audio_submix_render(mix, first, 512)); for (float value : first) EXPECT_FLOAT_EQ(value, 0);
    ASSERT_TRUE(radiant_speech_info(&doc, target, &after)); EXPECT_DOUBLE_EQ(before.position, after.position);
    ASSERT_TRUE(radiant_speech_command(&doc, target, "resume")); ASSERT_TRUE(audio_submix_render(mix, second, 512));
    for (unsigned i = 0; i < 1024; i++) EXPECT_NEAR(second[i], control[32 * 2 + i] * .5f, 1e-6);
}
TEST_F(Scene3dAudioTest, SpeechQueueKeepsSeparateNamedRoutesWhenTheSharedVoiceAdvances) {
    fake_speech(); auto* bus = element("audio-bus", root); attr(bus, "id", "muted"); attr(bus, "mute", "true"); attr(bus, "smoothing", "0");
    RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull); auto route = bus_identity(packet.get(), "muted");
    auto first = audio_fixture_speech(root), second = audio_fixture_speech(root); ASSERT_NE(first, 0u); ASSERT_NE(second, 0u);
    ASSERT_FALSE(item_is_error(provider_route("speech", first, "muted", route))); ASSERT_TRUE(radiant_speech_tick(&doc));
    float output[1024 * 2]; auto mix = radiant_document_submix(&doc); ASSERT_TRUE(audio_submix_render(mix, output, 1024)); for (float v : output) EXPECT_FLOAT_EQ(v, 0);
    ASSERT_TRUE(radiant_speech_command(&doc, first, "cancel")); ASSERT_TRUE(radiant_speech_tick(&doc)); ASSERT_TRUE(audio_submix_render(mix, output, 1024));
    double energy = 0; for (float v : output) energy += v * v; EXPECT_GT(energy, 1e-6); result.set(provider_read("speech", second));
    ASSERT_FALSE(item_is_error(result.get())); EXPECT_EQ(ItemReader(item_attr(result.get(), "route").to_const()).asUInt64(), 0u);
}
TEST_F(Scene3dAudioTest, GraphOwnerRemovalFailsActiveSpeechAndUnvoicedMidiWithoutReplayingEither) {
    fake_speech(); auto* shell = element("div"); auto* owner = element("span", shell); ASSERT_TRUE(shell->append_child(root)); doc.root = lam::up(shell); doc.advance_mutation_epoch();
    auto* bus = element("audio-bus", root); attr(bus, "id", "providers"); RootFrame roots(1); Rooted<Item> packet(roots, read_audio());
    auto route = bus_identity(packet.get(), "providers"), midi = audio_fixture_midi(owner, .2), speech = audio_fixture_speech(owner), queued = audio_fixture_speech(owner);
    ASSERT_NE(midi, 0u); ASSERT_NE(speech, 0u); ASSERT_NE(queued, 0u); ASSERT_TRUE(radiant_speech_command(&doc, queued, "pause"));
    ASSERT_FALSE(item_is_error(provider_route("midi", midi, "providers", route))); ASSERT_FALSE(item_is_error(provider_route("speech", speech, "providers", route)));
    ASSERT_FALSE(item_is_error(provider_route("speech", queued, "providers", route)));
    ASSERT_TRUE(radiant_speech_tick(&doc)); float output[64 * 2]; auto mix = radiant_document_submix(&doc); ASSERT_TRUE(audio_submix_render(mix, output, 64));
    ASSERT_TRUE(shell->remove_child(root)); doc.advance_mutation_epoch(); radiant_audio_tick(&doc, 0); EXPECT_FALSE(radiant_speech_tick(&doc));
    AudioProviderInfo midi_info, speech_info; ASSERT_TRUE(radiant_midi_routing(&doc, midi, &midi_info)); ASSERT_TRUE(radiant_speech_routing(&doc, speech, &speech_info));
    EXPECT_STREQ(midi_info.state, "error"); EXPECT_STREQ(speech_info.state, "error"); EXPECT_EQ(midi_info.loss, AUDIO_VOICE_ROUTE_LOST); EXPECT_EQ(speech_info.loss, AUDIO_VOICE_ROUTE_LOST);
    EXPECT_FALSE(midi_info.route_valid); EXPECT_FALSE(speech_info.route_valid); ASSERT_TRUE(audio_submix_render(mix, output, 64)); for (float v : output) EXPECT_FLOAT_EQ(v, 0);
    ASSERT_TRUE(radiant_speech_routing(&doc, queued, &speech_info)); EXPECT_STREQ(speech_info.state, "error"); EXPECT_EQ(speech_info.loss, AUDIO_VOICE_ROUTE_LOST);
    EXPECT_FALSE(radiant_midi_command(&doc, midi, "play", 0)); EXPECT_FALSE(radiant_speech_command(&doc, speech, "resume"));
}
TEST_F(Scene3dAudioTest, UnactivatedNetworkProvidersCanPrepareRoutesAndPlayMutedButCannotBecomeAudible) {
    fake_speech(); NetworkOrigin origin(&doc); ASSERT_NE(origin.network, nullptr);
    auto* bus = element("audio-bus", root); attr(bus, "id", "providers"); RootFrame roots(1); Rooted<Item> packet(roots, read_audio());
    auto route = bus_identity(packet.get(), "providers"), midi = audio_fixture_midi(root, .2); ASSERT_NE(midi, 0u);
    ASSERT_FALSE(item_is_error(provider_route("midi", midi, "providers", route))); EXPECT_FALSE(radiant_midi_command(&doc, midi, "play", 0));
    ASSERT_TRUE(radiant_midi_command(&doc, midi, "volume", 0)); ASSERT_TRUE(radiant_midi_command(&doc, midi, "play", 0));
    EXPECT_EQ(audio_fixture_speech(root), 0u); auto speech = audio_fixture_speech(root, "go", 0); ASSERT_NE(speech, 0u);
    ASSERT_FALSE(item_is_error(provider_route("speech", speech, "providers", route))); ASSERT_TRUE(radiant_speech_tick(&doc));
    float output[512 * 2]; auto mix = radiant_document_submix(&doc); ASSERT_TRUE(audio_submix_render(mix, output, 512)); for (float sample : output) EXPECT_FLOAT_EQ(sample, 0);
    EXPECT_FALSE(radiant_midi_command(&doc, midi, "volume", 1)); EXPECT_FALSE(radiant_document_may_start_audio(&doc));
    radiant_audio_note_activation(&doc); EXPECT_TRUE(radiant_midi_command(&doc, midi, "volume", 1));
}
TEST_F(Scene3dAudioTest, AudibleDefaultDetachmentAndSpeechResumeRequireActivationAfterOriginChanges) {
    fake_speech(); auto* bus = element("audio-bus", root); attr(bus, "id", "providers"); attr(bus, "mute", "true");
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); auto route = bus_identity(packet.get(), "providers");
    auto midi = audio_fixture_midi(root, .2), speech = audio_fixture_speech(root); ASSERT_NE(midi, 0u); ASSERT_NE(speech, 0u);
    ASSERT_FALSE(item_is_error(provider_route("midi", midi, "providers", route))); ASSERT_FALSE(item_is_error(provider_route("speech", speech, "providers", route)));
    ASSERT_TRUE(radiant_midi_command(&doc, midi, "play", 0)); ASSERT_TRUE(radiant_speech_tick(&doc));
    float output[512 * 2]; ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), output, 512)); ASSERT_TRUE(radiant_speech_tick(&doc));
    Url* local = doc.url; doc.url = lam::own(url_parse("https://example.test/scene"));
    EXPECT_TRUE(item_is_error(provider_route("midi", midi, nullptr, 0, route))); EXPECT_TRUE(item_is_error(provider_route("speech", speech, nullptr, 0, route)));
    // editing the shared bus must preserve the same audible gate as explicit provider rewiring.
    attr(bus, "mute", "false"); EXPECT_TRUE(item_is_error(read_audio())); attr(bus, "mute", "true");
    ASSERT_TRUE(radiant_midi_command(&doc, midi, "pause", 0));
    attr(bus, "mute", "false"); EXPECT_TRUE(item_is_error(read_audio()));
    ASSERT_TRUE(radiant_speech_command(&doc, speech, "pause")); EXPECT_FALSE(item_is_error(read_audio())); attr(bus, "mute", "true");
    ASSERT_FALSE(item_is_error(provider_route("midi", midi, nullptr, 0, route))); ASSERT_FALSE(item_is_error(provider_route("speech", speech, nullptr, 0, route)));
    EXPECT_FALSE(radiant_midi_command(&doc, midi, "play", 0)); EXPECT_FALSE(radiant_speech_command(&doc, speech, "resume"));
    radiant_audio_note_activation(&doc); EXPECT_TRUE(radiant_midi_command(&doc, midi, "play", 0)); EXPECT_TRUE(radiant_speech_command(&doc, speech, "resume"));
    url_destroy(doc.url); doc.url = lam::own(local);
}
TEST_F(Scene3dAudioTest, QueuedPlayStartsAtTheRequestedDocumentSample) {
    speaker(); ASSERT_FALSE(item_is_error(upload()));
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); ASSERT_FALSE(item_is_error(packet.get()));
    RootedValueBuilder event(RootedValueBuilder::DATA_MAP), events(true), payload(RootedValueBuilder::DATA_MAP);
    event.put("source", Item{.item=s2it(heap_create_name("speaker"))});
    event.put("identity", source_row(packet.get()).get("identity").item());
    event.put("clip_identity", item_attr(ItemReader(item_attr(packet.get(), "clips").to_const()).asArray().get(0).item(), "identity"));
    event.put("op", Item{.item=s2it(heap_create_name("play"))}); event.put("frame", box_uint64_value(17));
    events.append(event.value.get()); ticket(&payload); payload.put("epoch", box_uint64_value(1));
    payload.put("sequence", box_uint64_value(1)); payload.put("events", events.value.get());
    ASSERT_FALSE(item_is_error(call_audio("audio_schedule", payload.value.get())));
    float output[64 * 2]; ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), output, 64));
    for (unsigned i = 0; i < 64; i++) EXPECT_NEAR(output[i * 2 + 1], i < 17 ? 0 : .5, 1e-6);
}
TEST_F(Scene3dAudioTest, OutputFreeRenderJobsProduceExactCuePcmWithoutAdvancingLiveAudio) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(3);
    Rooted<Item> packet(roots, read_audio()), job(roots, ItemNull), output(roots, ItemNull);
    RootedValueBuilder events(true), request(RootedValueBuilder::DATA_MAP); events.append(cue(packet.get(), "play", 17));
    events.append(cue(packet.get(), "stop", 64));
    ticket(&request); request.put("frames", box_uint64_value(64)); request.put("events", events.value.get());
    job.set(call_audio("audio_render_open", request.value.get())); ASSERT_FALSE(item_is_error(job.get()));
    RootedValueBuilder step(RootedValueBuilder::DATA_MAP); ticket(&step); step.put("job", item_attr(job.get(), "job")); step.put("frames", box_uint64_value(64));
    job.set(call_audio("audio_render_step", step.value.get())); ASSERT_FALSE(item_is_error(job.get()));
    EXPECT_EQ(cue_count(job.get(), "history"), 2u); EXPECT_EQ(cue_row(job.get(), "history", 1).get("actual").asUInt64(), 64u);
    output.set(call_audio("audio_render_read", step.value.get())); ASSERT_FALSE(item_is_error(output.get()));
    Item bytes = item_attr(output.get(), "data"); ASSERT_EQ(get_type_id(bytes), LMD_TYPE_BINARY); ASSERT_EQ(bytes.get_binary()->len, 64u * 8);
    for (unsigned i = 0; i < 64; i++) EXPECT_NEAR(render_sample(output.get(), i), i < 17 ? 0 : .5, 1e-6);
    EXPECT_EQ(radiant_audio_frame(&doc), 0u); EXPECT_FALSE(radiant_audio_frames_pending(&doc));
}
TEST_F(Scene3dAudioTest, RenderJobsAdmitIndependentMidiProvidersWithoutAdvancingLiveTransport) {
    auto midi = audio_fixture_midi(root, .2); ASSERT_NE(midi, 0u);
    RootFrame roots(3); Rooted<Item> packet(roots, read_audio()), job(roots, render_provider_open("midi", midi)), output(roots, ItemNull);
    ASSERT_FALSE(item_is_error(packet.get()));
    ASSERT_FALSE(item_is_error(job.get())) << (it2err(job.get()) ? it2err(job.get())->message : "unallocated error"); auto id = render_id(job.get());
    job.set(render_command("audio_render_step", id, 480)); ASSERT_FALSE(item_is_error(job.get()));
    output.set(render_command("audio_render_read", id, 480)); ASSERT_FALSE(item_is_error(output.get()));
    double energy = 0; for (unsigned i = 0; i < 480; i++) { double sample = render_sample(output.get(), i); energy += sample * sample; }
    EXPECT_GT(energy, 0); MidiSnapshot live; ASSERT_TRUE(radiant_midi_info(&doc, midi, &live));
    EXPECT_EQ(live.state, MIDI_READY); EXPECT_EQ(live.position, 0); EXPECT_EQ(radiant_audio_frame(&doc), 0u);
}
TEST_F(Scene3dAudioTest, ProviderJobsRetainMidiControlsAndPcmAfterCloseAcrossStepPartitions) {
    auto* quiet = element("audio-bus", root); attr(quiet, "id", "quiet"); attr(quiet, "gain", ".5"); attr(quiet, "smoothing", "0");
    RootFrame roots(7); Rooted<Item> packet(roots, read_audio()), one(roots, ItemNull), many(roots, ItemNull), half(roots, ItemNull),
        first(roots, ItemNull), second(roots, ItemNull), third(roots, ItemNull);
    auto midi = audio_fixture_midi(root, .2); ASSERT_NE(midi, 0u);
    ASSERT_TRUE(radiant_midi_command(&doc, midi, "volume", .4)); ASSERT_TRUE(radiant_midi_command(&doc, midi, "speed", .5));
    ASSERT_TRUE(radiant_midi_command(&doc, midi, "play", 0)); float live[64 * 2]; ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), live, 64));
    MidiSnapshot before, after; ASSERT_TRUE(radiant_midi_info(&doc, midi, &before));
    one.set(render_provider_open("midi", midi, 1024, "master", .01)); many.set(render_provider_open("midi", midi, 1024, "master", .01));
    half.set(render_provider_open("midi", midi, 1024, "quiet", .01));
    ASSERT_FALSE(item_is_error(one.get())); ASSERT_FALSE(item_is_error(many.get())); ASSERT_FALSE(item_is_error(half.get()));
    ASSERT_TRUE(radiant_midi_info(&doc, midi, &after)); EXPECT_EQ(after.state, before.state); EXPECT_EQ(after.position, before.position);
    ASSERT_TRUE(radiant_audio_close(&doc, midi)); auto a = render_id(one.get()), b = render_id(many.get());
    ASSERT_FALSE(item_is_error(render_command("audio_render_step", a, 1024)));
    for (unsigned done = 0; done < 1024;) { unsigned count = 1024 - done < 37 ? 1024 - done : 37; ASSERT_FALSE(item_is_error(render_command("audio_render_step", b, count))); done += count; }
    first.set(render_command("audio_render_read", a, 1024)); second.set(render_command("audio_render_read", b, 1024));
    ASSERT_FALSE(item_is_error(first.get())); ASSERT_FALSE(item_is_error(second.get()));
    EXPECT_EQ(memcmp(binary_data(item_attr(first.get(), "data").get_binary()), binary_data(item_attr(second.get(), "data").get_binary()), 1024 * 8), 0);
    ASSERT_FALSE(item_is_error(render_command("audio_render_step", render_id(half.get()), 1024)));
    third.set(render_command("audio_render_read", render_id(half.get()), 1024)); ASSERT_FALSE(item_is_error(third.get()));
    for (unsigned i = 0; i < 1024; i++) for (unsigned channel = 0; channel < 2; channel++) EXPECT_NEAR(render_sample(third.get(), i, channel), render_sample(first.get(), i, channel) * .5f, 1e-6);
    double energy = 0; for (unsigned i = 0; i < 1024; i++) energy += render_sample(first.get(), i) * render_sample(first.get(), i);
    EXPECT_GT(energy, 0); EXPECT_EQ(radiant_audio_frame(&doc), 64u);
}
TEST_F(Scene3dAudioTest, MixedSpeechAndClipJobsMatchIndependentInputsAfterUtteranceCancellation) {
    fake_speech(); speaker(); ASSERT_FALSE(item_is_error(upload())); auto speech = audio_fixture_speech(root, "go go", .5f); ASSERT_NE(speech, 0u);
    RootFrame roots(6); Rooted<Item> packet(roots, read_audio()), voice(roots, render_provider_open("speech", speech, 480, "master", .05)),
        clip(roots, render_open(packet.get(), 480, 0)), mixed(roots, ItemNull), output(roots, ItemNull), result(roots, ItemNull);
    ASSERT_FALSE(item_is_error(voice.get())); ASSERT_FALSE(item_is_error(clip.get()));
    RootedValueBuilder events(true); events.append(cue(packet.get(), "play", 0));
    mixed.set(render_provider_open("speech", speech, 480, "master", .05, events.value.get())); ASSERT_FALSE(item_is_error(mixed.get()));
    ASSERT_TRUE(radiant_speech_command(&doc, speech, "cancel")); float expected[480 * 2] = {};
    for (auto id : {render_id(voice.get()), render_id(clip.get())}) {
        ASSERT_FALSE(item_is_error(render_command("audio_render_step", id, 480))); output.set(render_command("audio_render_read", id, 480)); ASSERT_FALSE(item_is_error(output.get()));
        for (unsigned frame = 0; frame < 480; frame++) for (unsigned channel = 0; channel < 2; channel++) expected[frame * 2 + channel] += render_sample(output.get(), frame, channel);
    }
    ASSERT_FALSE(item_is_error(render_command("audio_render_step", render_id(mixed.get()), 480)));
    result.set(render_command("audio_render_read", render_id(mixed.get()), 480)); ASSERT_FALSE(item_is_error(result.get()));
    for (unsigned frame = 0; frame < 480; frame++) for (unsigned channel = 0; channel < 2; channel++) EXPECT_NEAR(render_sample(result.get(), frame, channel), expected[frame * 2 + channel], 1e-6);
    EXPECT_EQ(radiant_audio_frame(&doc), 0u); SpeechInfo info; ASSERT_TRUE(radiant_speech_info(&doc, speech, &info)); EXPECT_EQ(info.state, SPEECH_CANCELLED);
}
TEST_F(Scene3dAudioTest, UnactivatedNetworkProviderJobsUsePrivateOutputWithoutStartingLiveTransports) {
    fake_speech(); RootFrame roots(3); Rooted<Item> packet(roots, read_audio()), job(roots, ItemNull), output(roots, ItemNull);
    NetworkOrigin origin(&doc); ASSERT_NE(origin.network, nullptr); audio_bus_set_offline(false);
    auto midi = audio_fixture_midi(root, .2); ASSERT_NE(midi, 0u); EXPECT_FALSE(radiant_midi_command(&doc, midi, "play", 0));
    radiant_audio_grant_activation(true); auto speech = audio_fixture_speech(root, "go", .5f); ASSERT_NE(speech, 0u);
    ASSERT_TRUE(radiant_speech_command(&doc, speech, "pause")); radiant_audio_grant_activation(false);
    SpeechInfo before; ASSERT_TRUE(radiant_speech_info(&doc, speech, &before));
    const struct { const char* name; uint64_t token; } providers[] = {{"midi", midi}, {"speech", speech}};
    for (const auto& provider : providers) {
        job.set(render_provider_open(provider.name, provider.token, 480)); ASSERT_FALSE(item_is_error(job.get()));
        auto id = render_id(job.get()); ASSERT_FALSE(item_is_error(render_command("audio_render_step", id, 480)));
        output.set(render_command("audio_render_read", id, 480)); ASSERT_FALSE(item_is_error(output.get()));
        double energy = 0; for (unsigned i = 0; i < 480; i++) energy += render_sample(output.get(), i) * render_sample(output.get(), i); EXPECT_GT(energy, 0);
    }
    EXPECT_FALSE(radiant_document_may_start_audio(&doc)); EXPECT_EQ(radiant_audio_frame(&doc), 0u);
    MidiSnapshot midi_info; SpeechInfo speech_info; ASSERT_TRUE(radiant_midi_info(&doc, midi, &midi_info)); ASSERT_TRUE(radiant_speech_info(&doc, speech, &speech_info));
    EXPECT_EQ(midi_info.state, MIDI_READY); EXPECT_EQ(midi_info.position, 0); EXPECT_EQ(speech_info.state, before.state); EXPECT_EQ(speech_info.position, before.position);
}
TEST_F(Scene3dAudioTest, ProviderJobsRetireWithTheirSceneWhileCopiedReadResultsSurvive) {
    RootFrame roots(3); Rooted<Item> packet(roots, read_audio()), job(roots, ItemNull), output(roots, ItemNull);
    auto midi = audio_fixture_midi(root, .2); ASSERT_NE(midi, 0u); job.set(render_provider_open("midi", midi)); ASSERT_FALSE(item_is_error(job.get()));
    auto id = render_id(job.get()), session = ItemReader(item_attr(packet.get(), "session").to_const()).asUInt64();
    ASSERT_FALSE(item_is_error(render_command("audio_render_step", id, 64))); output.set(render_command("audio_render_read", id, 64)); ASSERT_FALSE(item_is_error(output.get()));
    float first = render_sample(output.get(), 17);
    doc.root = nullptr; doc.advance_mutation_epoch(); radiant_audio_tick(&doc, 0);
    AudioRenderSnapshot snapshot; EXPECT_FALSE(audio_render_snapshot(&doc, session, id, &snapshot));
    EXPECT_FLOAT_EQ(render_sample(output.get(), 17), first);
}
TEST_F(Scene3dAudioTest, ProviderQuotaAndInvalidPeerRejectionPreserveEarlierJobsAndReleaseSnapshots) {
    RootFrame roots(3); Rooted<Item> packet(roots, read_audio()), peer(roots, ItemNull), rejected(roots, ItemNull);
    auto midi = audio_fixture_midi(root, .2); ASSERT_NE(midi, 0u); peer.set(render_provider_open("midi", midi)); ASSERT_FALSE(item_is_error(peer.get()));
    DomDocument foreign; const char* foreign_error = nullptr;
    EXPECT_EQ(radiant_audio_provider_snapshot(&foreign, radiant_audio_provider("midi"), midi, 0, 480, &foreign_error), 0u);
    EXPECT_NE(foreign_error, nullptr); EXPECT_EQ(foreign.resources.get(), nullptr);
    ReaderReservations reservations{&doc};
    ASSERT_TRUE(reservations.fill_to(AUDIO_SCENE_READERS));
    EXPECT_EQ(radiant_audio_storage_acquire(&doc, 1), 0u);
    rejected.set(render_provider_open("midi", midi)); EXPECT_TRUE(item_is_error(rejected.get()));
    ASSERT_FALSE(item_is_error(render_command("audio_render_step", render_id(peer.get()), 480)));
    reservations.release();
    size_t before_players, before_bytes, players, bytes; ASSERT_TRUE(radiant_audio_usage(&doc, &before_players, &before_bytes));
    RootedValueBuilder providers(true), request(RootedValueBuilder::DATA_MAP);
    for (auto token : {midi, UINT64_MAX}) {
        RootedValueBuilder provider(RootedValueBuilder::DATA_MAP); provider.put("provider", Item{.item=s2it(heap_create_name("midi"))}); provider.put("token", box_uint64_value(token)); providers.append(provider.value.get());
    }
    ticket(&request); request.put("frames", box_uint64_value(480)); request.put("providers", providers.value.get());
    rejected.set(call_audio("audio_render_open", request.value.get())); EXPECT_TRUE(item_is_error(rejected.get()));
    ASSERT_TRUE(radiant_audio_usage(&doc, &players, &bytes)); EXPECT_EQ(players, before_players); EXPECT_EQ(bytes, before_bytes);
    for (double position : {-1., .3}) EXPECT_TRUE(item_is_error(render_provider_open("midi", midi, 480, "master", position)));
    EXPECT_TRUE(item_is_error(render_provider_open("unsupported", midi))); EXPECT_TRUE(item_is_error(render_provider_open("midi", midi, 480, "missing")));
    rejected.set(render_provider_open("midi", midi)); EXPECT_FALSE(item_is_error(rejected.get()));
}
TEST_F(Scene3dAudioTest, NetworkRenderJobsRunWithOnlineOutputButNeverJoinOrActivateTheDevice) {
    audio_bus_set_offline(false); NetworkOrigin origin(&doc); ASSERT_NE(origin.network, nullptr);
    speaker(); ASSERT_FALSE(item_is_error(upload())); EXPECT_TRUE(item_is_error(transport("play")));
    RootFrame roots(3); Rooted<Item> packet(roots, read_audio()), job(roots, render_open(packet.get())), output(roots, ItemNull);
    ASSERT_FALSE(item_is_error(job.get())); uint64_t id = render_id(job.get()); float silence[64 * 2]; audio_bus_mix(silence, 64);
    for (float value : silence) EXPECT_FLOAT_EQ(value, 0); EXPECT_EQ(radiant_audio_frame(&doc), 0u);
    job.set(render_command("audio_render_snapshot", id)); EXPECT_EQ(ItemReader(item_attr(job.get(), "rendered").to_const()).asUInt64(), 0u);
    job.set(render_command("audio_render_step", id)); ASSERT_FALSE(item_is_error(job.get()));
    EXPECT_STREQ(ItemReader(item_attr(job.get(), "state").to_const()).asString()->chars, "complete");
    output.set(render_command("audio_render_read", id)); ASSERT_FALSE(item_is_error(output.get()));
    EXPECT_FLOAT_EQ(render_sample(output.get(), 17), .5f); EXPECT_FALSE(radiant_audio_frames_pending(&doc)); EXPECT_FALSE(radiant_document_may_start_audio(&doc));
    EXPECT_TRUE(item_is_error(transport("play")));
}
TEST_F(Scene3dAudioTest, RenderPlanRetainsCopiedAssetsSpatialParametersGraphAndResultsAcrossLiveReset) {
    auto* source = speaker(); attr(source, "bus", "effects"); auto* bus = element("audio-bus", root); attr(bus, "id", "effects");
    attr(bus, "gain", ".25"); attr(bus, "smoothing", "0"); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(4);
    Rooted<Item> packet(roots, read_audio()), job(roots, render_open(packet.get())), output(roots, ItemNull), replacement(roots, ItemNull);
    ASSERT_FALSE(item_is_error(job.get())); uint64_t id = render_id(job.get()), clip = cue_row(packet.get(), "clips").get("identity").asUInt64();
    attr(source, "position", "-1 0 0"); attr(source, "gain", ".25"); attr(bus, "gain", ".75"); replacement.set(upload(clip, 8192));
    ASSERT_FALSE(item_is_error(replacement.get())); ASSERT_TRUE(scene3d_seek(root, 0)); job.set(render_command("audio_render_step", id));
    ASSERT_FALSE(item_is_error(job.get())); output.set(render_command("audio_render_read", id)); ASSERT_FALSE(item_is_error(output.get()));
    for (unsigned i = 0; i < 64; i++) { EXPECT_NEAR(render_sample(output.get(), i, 0), 0, 1e-7); EXPECT_FLOAT_EQ(render_sample(output.get(), i), i < 17 ? 0 : .125f); }
    ASSERT_FALSE(item_is_error(render_command("audio_render_close", id))); EXPECT_FLOAT_EQ(render_sample(output.get(), 17), .125f);
    EXPECT_TRUE(item_is_error(render_command("audio_render_snapshot", id)));
}
TEST_F(Scene3dAudioTest, RenderDspTailsArePartitionIndependentAndFloatWavRoundTripsThroughTheDecoder) {
    auto* source = speaker(); attr(source, "loop", "false"); attr(source, "bus", "effects");
    auto* bus = element("audio-bus", root); attr(bus, "id", "effects"); attr(bus, "smoothing", "0");
    auto* effect = element("audio-effect", bus); attr(effect, "type", "delay"); attr(effect, "seconds", ".001"); attr(effect, "wet", "1"); attr(effect, "feedback", "0");
    ASSERT_FALSE(item_is_error(upload())); RootFrame roots(5); Rooted<Item> packet(roots, read_audio()), one(roots, render_open(packet.get(), 352)),
        many(roots, render_open(packet.get(), 352)), first(roots, ItemNull), second(roots, ItemNull);
    ASSERT_FALSE(item_is_error(one.get())); ASSERT_FALSE(item_is_error(many.get())); auto a = render_id(one.get()), b = render_id(many.get());
    ASSERT_FALSE(item_is_error(render_command("audio_render_step", a, 352))); unsigned parts[] = {7, 13, 31, 64, 237};
    for (unsigned count : parts) ASSERT_FALSE(item_is_error(render_command("audio_render_step", b, count)));
    first.set(render_command("audio_render_read", a, 352)); second.set(render_command("audio_render_read", b, 352));
    ASSERT_FALSE(item_is_error(first.get())); ASSERT_FALSE(item_is_error(second.get()));
    EXPECT_EQ(memcmp(binary_data(item_attr(first.get(), "data").get_binary()), binary_data(item_attr(second.get(), "data").get_binary()), 352 * 8), 0);
    for (unsigned i = 0; i < 352; i++) EXPECT_FLOAT_EQ(render_sample(first.get(), i), i >= 65 && i < 321 ? .5f : 0);
    one.set(render_command("audio_render_read", a, 0, 0, "wav_header")); ASSERT_FALSE(item_is_error(one.get()));
    unsigned char wav[AUDIO_RENDER_WAV_HEADER + 352 * 8]; Item header = item_attr(one.get(), "data"); ASSERT_EQ(header.get_binary()->len, AUDIO_RENDER_WAV_HEADER);
    memcpy(wav, binary_data(header.get_binary()), AUDIO_RENDER_WAV_HEADER); memcpy(wav + AUDIO_RENDER_WAV_HEADER, binary_data(item_attr(first.get(), "data").get_binary()), 352 * 8);
    EXPECT_EQ(read_le16(wav + 20), 3u); EXPECT_EQ(read_le32(wav + 46), 352u);
    RdtAudio* decoded = rdt_audio_open_bytes(wav, sizeof(wav)); ASSERT_NE(decoded, nullptr); ASSERT_TRUE(rdt_audio_play(decoded, 1));
    float samples[352 * 2] = {}; rdt_audio_mix(decoded, samples, 352, 0); rdt_audio_destroy(decoded);
    for (unsigned i = 0; i < 352; i++) EXPECT_FLOAT_EQ(samples[i * 2 + 1], render_sample(first.get(), i));
    size_t players, bytes; ASSERT_TRUE(radiant_audio_usage(&doc, &players, &bytes)); EXPECT_EQ(players, 1u); EXPECT_FALSE(radiant_audio_frames_pending(&doc));
}
TEST_F(Scene3dAudioTest, RenderReaderQuotaRejectsAnEntirePeerJobAndCancelReleasesOwnedStorage) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(3); Rooted<Item> packet(roots, read_audio()), job(roots, ItemNull), cancelled(roots, ItemNull);
    constexpr unsigned first_deadline = 17;
    RootedValueBuilder events(true), request(RootedValueBuilder::DATA_MAP);
    for (unsigned i = 0; i < AUDIO_CUE_CAPACITY; i++) events.append(cue(packet.get(), "play", first_deadline + i));
    ticket(&request); request.put("frames", box_uint64_value(first_deadline + AUDIO_CUE_CAPACITY));
    request.put("events", events.value.get());
    job.set(call_audio("audio_render_open", request.value.get())); ASSERT_FALSE(item_is_error(job.get())); auto id = render_id(job.get());
    size_t players, bytes, after;
    ASSERT_TRUE(radiant_audio_usage(&doc, &players, &bytes));
    EXPECT_EQ(players, AUDIO_CUE_CAPACITY + 2);
    // the peer can prepare its source and all but one cue reader before admission fails.
    constexpr size_t filled = AUDIO_SCENE_READERS - AUDIO_CUE_CAPACITY;
    ReaderReservations reservations{&doc};
    ASSERT_TRUE(reservations.fill_to(filled));
    ASSERT_TRUE(radiant_audio_usage(&doc, &players, &bytes));
    EXPECT_TRUE(item_is_error(call_audio("audio_render_open", request.value.get())));
    ASSERT_TRUE(radiant_audio_usage(&doc, &players, &after));
    EXPECT_EQ(players, filled);
    EXPECT_EQ(after, bytes);
    reservations.release();
    job.set(render_command("audio_render_snapshot", id));
    EXPECT_EQ(cue_count(job.get(), "pending"), AUDIO_CUE_CAPACITY);
    cancelled.set(render_command("audio_render_cancel", id)); ASSERT_FALSE(item_is_error(cancelled.get()));
    EXPECT_STREQ(ItemReader(item_attr(cancelled.get(), "state").to_const()).asString()->chars, "cancelled");
    EXPECT_EQ(ItemReader(item_attr(cancelled.get(), "bytes").to_const()).asUInt64(), 0u);
    EXPECT_EQ(cue_count(cancelled.get(), "history"), AUDIO_CUE_CAPACITY);
    ASSERT_TRUE(radiant_audio_usage(&doc, &players, &after)); EXPECT_EQ(players, 1u); EXPECT_TRUE(item_is_error(render_command("audio_render_read", id)));
    ASSERT_FALSE(item_is_error(render_command("audio_render_close", id))); EXPECT_TRUE(item_is_error(render_command("audio_render_snapshot", id)));
    job.set(render_open(packet.get())); ASSERT_FALSE(item_is_error(job.get())); EXPECT_NE(render_id(job.get()), id);
}
TEST_F(Scene3dAudioTest, RenderJobAndOutputReservationsHaveFiniteDocumentLimits) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), job(roots, ItemNull); uint64_t ids[4];
    for (auto& id : ids) { job.set(render_open(packet.get())); ASSERT_FALSE(item_is_error(job.get())); id = render_id(job.get()); }
    EXPECT_TRUE(item_is_error(render_open(packet.get()))); for (auto id : ids) ASSERT_FALSE(item_is_error(render_command("audio_render_close", id)));
    EXPECT_TRUE(item_is_error(render_open(packet.get(), AUDIO_RENDER_BYTES / 8 + 1)));
    for (unsigned i = 0; i < 2; i++) { job.set(render_open(packet.get(), AUDIO_RENDER_BYTES / 8)); ASSERT_FALSE(item_is_error(job.get())); ids[i] = render_id(job.get()); }
    EXPECT_TRUE(item_is_error(render_open(packet.get()))); ASSERT_FALSE(item_is_error(render_command("audio_render_cancel", ids[0])));
    ASSERT_FALSE(item_is_error(render_open(packet.get())));
}
TEST_F(Scene3dAudioTest, AdmittedRenderJobsSurviveInvalidLiveEditsButRetireWithTheirScene) {
    auto* source = speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), job(roots, render_open(packet.get()));
    ASSERT_FALSE(item_is_error(job.get())); uint64_t id = render_id(job.get()), session = ItemReader(item_attr(job.get(), "session").to_const()).asUInt64();
    attr(source, "spatial", "invalid"); EXPECT_TRUE(item_is_error(read_audio()));
    job.set(render_command("audio_render_step", id)); ASSERT_FALSE(item_is_error(job.get())); EXPECT_FALSE(item_is_error(render_command("audio_render_read", id)));
    doc.root = nullptr; radiant_audio_tick(&doc, 0); AudioRenderSnapshot native; EXPECT_FALSE(audio_render_snapshot(&doc, session, id, &native));
    size_t players, bytes; ASSERT_TRUE(radiant_audio_usage(&doc, &players, &bytes)); EXPECT_EQ(players, 0u);
}
TEST_F(Scene3dAudioTest, OfflineAuthoredGainAndRoutingEditsDoNotPublishToAnUnactivatedLivePlayer) {
    Url* local = doc.url; doc.url = lam::own(url_parse("https://example.test/scene"));
    auto* source = speaker(); attr(source, "gain", "0"); ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play")));
    RootFrame roots(3); Rooted<Item> packet(roots, read_audio()), job(roots, ItemNull), output(roots, ItemNull);
    attr(source, "gain", "1"); attr(source, "position", "-1 0 0"); auto* bus = element("audio-bus", root);
    attr(bus, "id", "master"); attr(bus, "gain", ".5"); attr(bus, "smoothing", "0");
    job.set(render_open(packet.get())); ASSERT_FALSE(item_is_error(job.get())); auto id = render_id(job.get()); pcm(0, 0);
    ASSERT_FALSE(item_is_error(render_command("audio_render_step", id))); output.set(render_command("audio_render_read", id)); ASSERT_FALSE(item_is_error(output.get()));
    EXPECT_FLOAT_EQ(render_sample(output.get(), 17, 0), .25f); EXPECT_NEAR(render_sample(output.get(), 17), 0, 1e-7);
    EXPECT_TRUE(item_is_error(read_audio())); EXPECT_FALSE(radiant_document_may_start_audio(&doc)); pcm(0, 0);
    url_destroy(doc.url); doc.url = lam::own(local);
}
TEST_F(Scene3dAudioTest, LiveDeviceMixAndRetirementLeaveExplicitRenderClocksAndReadersUntouched) {
    use_device_output();
    speaker(); ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play"))); RootFrame roots(3);
    Rooted<Item> packet(roots, read_audio()), job(roots, render_open(packet.get())), output(roots, ItemNull); ASSERT_FALSE(item_is_error(job.get())); auto id = render_id(job.get());
    float live[8 * 2]; audio_bus_mix(live, 8); EXPECT_NEAR(live[1], .5f, 1e-6); EXPECT_EQ(radiant_audio_frame(&doc), 8u);
    job.set(render_command("audio_render_step", id, 8)); ASSERT_FALSE(item_is_error(job.get())); audio_bus_retire_output();
    job.set(render_command("audio_render_step", id, 56)); ASSERT_FALSE(item_is_error(job.get())); output.set(render_command("audio_render_read", id));
    ASSERT_FALSE(item_is_error(output.get())); for (unsigned i = 0; i < 64; i++) EXPECT_FLOAT_EQ(render_sample(output.get(), i), i < 17 ? 0 : .5f);
    EXPECT_EQ(radiant_audio_frame(&doc), 8u); EXPECT_STREQ(ItemReader(item_attr(job.get(), "state").to_const()).asString()->chars, "complete");
}
TEST_F(Scene3dAudioTest, RenderSceneDeadlinesAndOptInPitchUseThePrivateVirtualScale) {
    auto* source = speaker(); attr(source, "loop", "false"); attr(source, "pitch_follow", "true"); ASSERT_FALSE(item_is_error(upload()));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"time_scale","value":0.5})"))); ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"pause"})")));
    RootFrame roots(3); Rooted<Item> packet(roots, read_audio()), job(roots, ItemNull), output(roots, ItemNull);
    RootedValueBuilder events(true), request(RootedValueBuilder::DATA_MAP); events.append(cue(packet.get(), "play", 0, 0, nullptr, .001));
    ticket(&request); request.put("frames", box_uint64_value(192)); request.put("events", events.value.get()); request.put("time_scale", push_d(2));
    job.set(call_audio("audio_render_open", request.value.get())); ASSERT_FALSE(item_is_error(job.get())); auto id = render_id(job.get());
    job.set(render_command("audio_render_step", id, 192)); ASSERT_FALSE(item_is_error(job.get()));
    EXPECT_EQ(cue_row(job.get(), "history").get("actual").asUInt64(), 24u); output.set(render_command("audio_render_read", id, 192));
    ASSERT_FALSE(item_is_error(output.get())); for (unsigned i = 0; i < 192; i++) EXPECT_FLOAT_EQ(render_sample(output.get(), i), i >= 24 && i < 152 ? .5f : 0);
    EXPECT_EQ(radiant_audio_frame(&doc), 0u);
}
TEST_F(Scene3dAudioTest, RenderCountsRejectFractionalNegativeOversizedAndUnavailableRanges) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), job(roots, render_open(packet.get()));
    ASSERT_FALSE(item_is_error(job.get())); auto id = render_id(job.get());
    for (double count : {-1., .5, 4097.}) {
        RootedValueBuilder request(RootedValueBuilder::DATA_MAP); ticket(&request); request.put("job", box_uint64_value(id)); request.put("frames", push_d(count));
        EXPECT_TRUE(item_is_error(call_audio("audio_render_step", request.value.get())));
    }
    EXPECT_TRUE(item_is_error(render_command("audio_render_read", id))); EXPECT_TRUE(item_is_error(render_command("audio_render_step", id, 0)));
    ASSERT_FALSE(item_is_error(render_command("audio_render_step", id, 32))); EXPECT_TRUE(item_is_error(render_command("audio_render_read", id, 33)));
    EXPECT_TRUE(item_is_error(render_command("audio_render_read", id, 1, UINT64_MAX))); ASSERT_FALSE(item_is_error(render_command("audio_render_step", id, 32)));
    ASSERT_FALSE(item_is_error(render_command("audio_render_step", id))); job.set(render_command("audio_render_snapshot", id));
    EXPECT_EQ(cue_count(job.get(), "history"), 1u); EXPECT_EQ(ItemReader(item_attr(job.get(), "rendered").to_const()).asUInt64(), 64u);
}
TEST_F(Scene3dAudioTest, QueuedTransportUsesExactDeadlinesAcrossCallbackPartitionsAndReclaimsReaders) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    RootedValueBuilder events(true); const char* ops[] = {"play", "pause", "resume", "stop"}; uint64_t frames[] = {17, 29, 43, 59};
    for (unsigned i = 0; i < 4; i++) events.append(cue(packet.get(), ops[i], frames[i]));
    result.set(schedule(events.value.get())); ASSERT_FALSE(item_is_error(result.get())); EXPECT_EQ(cue_count(result.get(), "cue_pending"), 4u);
    float output[80 * 2]; unsigned partitions[] = {7, 13, 31, 29}, offset = 0;
    for (unsigned count : partitions) { ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), output + offset * 2, count)); offset += count; }
    for (unsigned i = 0; i < 80; i++) EXPECT_NEAR(output[i * 2 + 1], (i >= 17 && i < 29) || (i >= 43 && i < 59) ? .5 : 0, 1e-6);
    result.set(read_audio()); ASSERT_FALSE(item_is_error(result.get())); EXPECT_EQ(cue_count(result.get(), "cue_pending"), 0u);
    ASSERT_EQ(cue_count(result.get(), "cue_history"), 4u);
    for (unsigned i = 0; i < 4; i++) { auto row = cue_row(result.get(), "cue_history", i); uint64_t actual = 0;
        EXPECT_STREQ(row.get("status").asString()->chars, "applied"); ASSERT_TRUE(scene3d_counter(row.get("actual"), &actual)); EXPECT_EQ(actual, frames[i]); }
    EXPECT_STREQ(source_row(result.get()).get("state").asString()->chars, "ready");
    EXPECT_EQ(source_row(result.get()).get("cursor").asFloat(), 0); EXPECT_FALSE(radiant_audio_frames_pending(&doc));
    EXPECT_EQ(ItemReader(item_attr(result.get(), "document_players").to_const()).asUInt64(), 2);
}
TEST_F(Scene3dAudioTest, IdenticalBatchRetriesKeepTheirIdsAndNeverRestartCompletedPlayback) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    RootedValueBuilder events(true); events.append(cue(packet.get(), "play", 17));
    result.set(schedule(events.value.get())); ASSERT_FALSE(item_is_error(result.get())); pcm(0, 0, 16); pcm(0, 0, 1); pcm(0, .5f, 32);
    result.set(schedule(events.value.get())); ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_EQ(cue_count(result.get(), "cue_pending"), 0u); EXPECT_EQ(cue_count(result.get(), "cue_history"), 1u);
    EXPECT_NEAR(source_row(result.get()).get("cursor").asFloat(), 32.0 / AUDIO_BUS_RATE, 1e-10);
    EXPECT_TRUE(item_is_error(queue(packet.get(), "play", 18))); EXPECT_TRUE(item_is_error(queue(packet.get(), "play", 17, 2)));
    result.set(schedule(events.value.get())); EXPECT_FALSE(item_is_error(result.get())); EXPECT_EQ(cue_count(result.get(), "cue_history"), 1u);
}
TEST_F(Scene3dAudioTest, LatePoliciesRejectDropOrDeliverAtTheNextDocumentSample) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    pcm(0, 0, 32); EXPECT_TRUE(item_is_error(queue(packet.get(), "play", 17)));
    result.set(queue(packet.get(), "play", 17, 1, 1, "drop")); ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_STREQ(cue_row(result.get(), "cue_history").get("status").asString()->chars, "dropped_late"); pcm(0, 0);
    result.set(queue(packet.get(), "play", 17, 2, 1, "now")); ASSERT_FALSE(item_is_error(result.get())); pcm(0, .5f);
    result.set(read_audio()); auto row = cue_row(result.get(), "cue_history", 1); EXPECT_EQ(row.get("actual").asUInt64(), 40);
}
TEST_F(Scene3dAudioTest, InvalidQueuePeersAndStaleIdentitiesRejectBeforeReaderAdmission) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    RootedValueBuilder events(true); events.append(cue(packet.get(), "play", 100));
    uint64_t identity; ASSERT_TRUE(scene3d_counter(source_row(packet.get()).get("identity"), &identity));
    events.append(cue(packet.get(), "play", 200, 0, nullptr, -1, identity + 1)); EXPECT_TRUE(item_is_error(schedule(events.value.get())));
    RootedValueBuilder stale(true); stale.append(cue(packet.get(), "play", 100, 0, nullptr, -1, 0, UINT64_MAX)); EXPECT_TRUE(item_is_error(schedule(stale.value.get())));
    EXPECT_TRUE(item_is_error(queue(packet.get(), "play", 100, 1, 2))); EXPECT_TRUE(item_is_error(queue(packet.get(), "play", 100, 2)));
    result.set(read_audio()); EXPECT_EQ(cue_count(result.get(), "cue_pending"), 0u);
    EXPECT_EQ(ItemReader(item_attr(result.get(), "document_players").to_const()).asUInt64(), 1); EXPECT_FALSE(radiant_audio_frames_pending(&doc));
}
TEST_F(Scene3dAudioTest, QueuedClipsRetainTheirOriginalPcmAcrossAssetReplacementDropAndRetry) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    uint64_t identity; ASSERT_TRUE(scene3d_counter(cue_row(packet.get(), "clips").get("identity"), &identity));
    RootedValueBuilder events(true); events.append(cue(packet.get(), "play", 17)); ASSERT_FALSE(item_is_error(schedule(events.value.get())));
    result.set(upload(identity, 8192)); ASSERT_FALSE(item_is_error(result.get()));
    RootedValueBuilder drop(RootedValueBuilder::DATA_MAP); ticket(&drop); drop.put("id", Item{.item=s2it(heap_create_name("tone"))});
    drop.put("identity", cue_row(result.get(), "clips").get("identity").item()); ASSERT_FALSE(item_is_error(call_audio("audio_clip_drop", drop.value.get())));
    float output[64 * 2]; ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), output, 64));
    for (unsigned i = 0; i < 64; i++) EXPECT_NEAR(output[i * 2 + 1], i < 17 ? 0 : .5, 1e-6);
    result.set(schedule(events.value.get())); ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_EQ(source_row(result.get()).get("playing_clip").asUInt64(), identity); EXPECT_EQ(cue_count(result.get(), "clips"), 0u);
    EXPECT_EQ(ItemReader(item_attr(result.get(), "document_players").to_const()).asUInt64(), 1);
}
TEST_F(Scene3dAudioTest, ArmedSourcesUseLatestSpatialGainAndPitchAtTheirDeadline) {
    auto* source = speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    ASSERT_FALSE(item_is_error(queue(packet.get(), "play", 17))); attr(source, "position", "-1 0 0"); attr(source, "gain", ".25"); attr(source, "pitch", "2");
    result.set(read_audio()); ASSERT_FALSE(item_is_error(result.get())); EXPECT_TRUE(source_row(result.get()).get("armed").asBool());
    float output[32 * 2]; ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), output, 32));
    for (unsigned i = 0; i < 32; i++) { EXPECT_NEAR(output[i * 2], i < 17 ? 0 : .125, 1e-6); EXPECT_NEAR(output[i * 2 + 1], 0, 1e-6); }
    result.set(read_audio()); EXPECT_NEAR(source_row(result.get()).get("cursor").asFloat(), 30.0 / AUDIO_BUS_RATE, 1e-10);
}
TEST_F(Scene3dAudioTest, SceneClockCuesHoldOnPauseRemapOnScaleAndLeavePitchOptIn) {
    auto* source = speaker(); ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"pause"})")));
    RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    result.set(queue(packet.get(), "play", 0, 1, 1, nullptr, .01)); ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_TRUE(cue_row(result.get(), "cue_pending").get("held").asBool()); EXPECT_FALSE(radiant_audio_frames_pending(&doc));
    pcm(0, 0, 32); ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"time_scale","value":2})")));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"play"})"))); result.set(read_audio());
    EXPECT_FALSE(cue_row(result.get(), "cue_pending").get("held").asBool()); EXPECT_FLOAT_EQ(source_row(result.get()).get("pitch").asFloat(), 1);
    float output[256 * 2]; ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), output, 256));
    for (unsigned i = 0; i < 256; i++) EXPECT_NEAR(output[i * 2 + 1], i < 240 ? 0 : .5, 1e-6);
    attr(source, "pitch_follow", "true"); result.set(read_audio()); ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_FLOAT_EQ(source_row(result.get()).get("pitch").asFloat(), 2);
}
TEST_F(Scene3dAudioTest, SceneOnlyPendingCuesWakeTheExistingCoordinatorAndStepCanReleaseAHeldCue) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    result.set(queue(packet.get(), "play", 0, 1, 1, nullptr, .05)); ASSERT_FALSE(item_is_error(result.get()));
    Scene3dRuntimeStats stats; ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root), &stats)); EXPECT_EQ(stats.active_services, 0u);
    ASSERT_TRUE(scene3d_runtime_advance(scene3d_runtime(root), .025)); EXPECT_NEAR(scene3d_runtime_sampled_time(scene3d_runtime(root)), .025, 1e-10);
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"pause"})"))); result.set(read_audio()); EXPECT_TRUE(cue_row(result.get(), "cue_pending").get("held").asBool());
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"step","ticks":3})"))); pcm(0, .5f);
    result.set(read_audio()); EXPECT_EQ(cue_count(result.get(), "cue_pending"), 0u); EXPECT_STREQ(cue_row(result.get(), "cue_history").get("status").asString()->chars, "applied");
}
TEST_F(Scene3dAudioTest, QueueResetCancelsOldEpochAndManualTransportCannotLeaveFutureStartsBehind) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    ASSERT_FALSE(item_is_error(queue(packet.get(), "play", 100))); ASSERT_FALSE(item_is_error(transport("pause"))); pcm(0, 0);
    result.set(read_audio()); EXPECT_EQ(cue_count(result.get(), "cue_pending"), 0u); EXPECT_FALSE(radiant_audio_frames_pending(&doc));
    ASSERT_FALSE(item_is_error(queue(packet.get(), "play", 100, 2))); ASSERT_TRUE(scene3d_seek(root, 0));
    result.set(read_audio()); EXPECT_EQ(ItemReader(item_attr(result.get(), "cue_epoch").to_const()).asUInt64(), 2);
    EXPECT_EQ(cue_count(result.get(), "cue_pending"), 0u); EXPECT_TRUE(item_is_error(queue(packet.get(), "play", 100, 3)));
    ASSERT_FALSE(item_is_error(queue(packet.get(), "play", 100, 1, 2))); ASSERT_FALSE(item_is_error(transport("stop"))); pcm(0, 0);
}
TEST_F(Scene3dAudioTest, QueueCapacityRejectsOverflowAndCancellationReleasesPreparedReadersDespiteInvalidEdits) {
    auto* source = speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    uint64_t sequence = 1;
    for (unsigned scheduled = 0; scheduled < AUDIO_CUE_LIVE_LIMIT; sequence++) {
        RootedValueBuilder events(true);
        for (unsigned i = 0; i < AUDIO_CUE_BATCH && scheduled < AUDIO_CUE_LIVE_LIMIT; i++, scheduled++)
            events.append(cue(packet.get(), "play", 100 + scheduled));
        ASSERT_FALSE(item_is_error(schedule(events.value.get(), sequence)));
    }
    EXPECT_TRUE(item_is_error(queue(packet.get(), "play", 100 + AUDIO_CUE_LIVE_LIMIT, sequence)));
    result.set(read_audio());
    ASSERT_EQ(cue_count(result.get(), "cue_pending"), AUDIO_CUE_LIVE_LIMIT);
    EXPECT_EQ(ItemReader(item_attr(result.get(), "document_players").to_const()).asUInt64(), AUDIO_CUE_LIVE_LIMIT + 2);
    attr(source, "spatial", "invalid"); RootedValueBuilder cancel(RootedValueBuilder::DATA_MAP); ticket(&cancel); cancel.put("epoch", box_uint64_value(1));
    result.set(call_audio("audio_cues_cancel", cancel.value.get())); ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_EQ(cue_count(result.get(), "cue_pending"), 0u);
    EXPECT_EQ(cue_count(result.get(), "cue_history"), AUDIO_CUE_HISTORY);
    EXPECT_EQ(ItemReader(item_attr(result.get(), "cue_history_dropped").to_const()).asUInt64(),
              AUDIO_CUE_LIVE_LIMIT - AUDIO_CUE_HISTORY);
    EXPECT_EQ(ItemReader(item_attr(result.get(), "document_players").to_const()).asUInt64(), 2u); EXPECT_FALSE(radiant_audio_frames_pending(&doc));
    attr(source, "spatial", "3d"); ASSERT_FALSE(item_is_error(queue(packet.get(), "play", 17, sequence)));
}
TEST_F(Scene3dAudioTest, DeviceLossAndRemovedSourcesCancelFutureCuesAndDoNotReplayThem) {
    use_device_output();
    auto* source = speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    ASSERT_FALSE(item_is_error(queue(packet.get(), "play", 100))); audio_bus_retire_output(); result.set(read_audio()); ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_EQ(cue_count(result.get(), "cue_pending"), 0u);
    auto* status = cue_row(result.get(), "cue_history").get("status").asString();
    ASSERT_NE(status, nullptr);
    EXPECT_STREQ(status->chars, "device_lost");
    EXPECT_EQ(ItemReader(item_attr(result.get(), "document_players").to_const()).asUInt64(), 2u); EXPECT_FALSE(radiant_audio_frames_pending(&doc));
    ASSERT_FALSE(item_is_error(queue(packet.get(), "play", 100, 2))); ASSERT_TRUE(root->remove_child(source)); doc.advance_mutation_epoch();
    result.set(read_audio()); ASSERT_FALSE(item_is_error(result.get())); EXPECT_EQ(cue_count(result.get(), "cue_pending"), 0u);
    EXPECT_EQ(ItemReader(item_attr(result.get(), "document_players").to_const()).asUInt64(), 1u); pcm(0, 0);
    doc.root = nullptr; radiant_audio_tick(&doc, 0); size_t players, bytes; ASSERT_TRUE(radiant_audio_usage(&doc, &players, &bytes)); EXPECT_EQ(players, 0u);
}
TEST_F(Scene3dAudioTest, PendingCuesKeepIdentityAcrossTemplateReplacementAndGraphicsLoss) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    ASSERT_FALSE(item_is_error(queue(packet.get(), "play", 17))); auto* previous = root; create_scene_root();
    attr(camera, "position", "0 0 0"); attr(camera, "target", "0 0 -1"); speaker();
    scene3d_follow_rebuild(&doc, previous, root); doc.root = lam::up(root); doc.advance_mutation_epoch(); result.set(read_audio());
    ASSERT_FALSE(item_is_error(result.get())); ASSERT_EQ(cue_count(result.get(), "cue_pending"), 1u);
    ASSERT_NE(snapshot(), nullptr); scene3d_context_lost(root); ASSERT_NE(snapshot(), nullptr);
    float output[32 * 2]; ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), output, 32));
    for (unsigned i = 0; i < 32; i++) EXPECT_NEAR(output[i * 2 + 1], i < 17 ? 0 : .5, 1e-6);
    result.set(read_audio()); EXPECT_EQ(cue_row(result.get(), "cue_history").get("id").asUInt64(), 1u);
}
TEST_F(Scene3dAudioTest, ArmedMutedNetworkSourcesCannotAcquirePositiveGainBeforeActivation) {
    Url* local = doc.url; doc.url = lam::own(url_parse("https://example.test/scene"));
    auto* source = speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull);
    EXPECT_TRUE(item_is_error(queue(packet.get(), "play", 17))); attr(source, "gain", "0"); packet.set(read_audio());
    ASSERT_FALSE(item_is_error(queue(packet.get(), "play", 17))); attr(source, "gain", "1"); EXPECT_TRUE(item_is_error(read_audio()));
    pcm(0, 0, 32); radiant_audio_note_activation(&doc); result.set(read_audio()); ASSERT_FALSE(item_is_error(result.get())); pcm(0, .5f);
    url_destroy(doc.url); doc.url = lam::own(local);
}
TEST_F(Scene3dAudioTest, FailedPeerVoiceReservationRollsBackEveryPreparedReaderAndKeepsExistingVoices) {
    speaker(); speaker("peer"); ASSERT_FALSE(item_is_error(upload()));
    unsigned char bytes[44 + 8 * 4]; size_t length = audio_fixture_wave(bytes, sizeof(bytes), AUDIO_BUS_RATE, 2, 8, 0, 0);
    uint64_t asset = radiant_audio_open(&doc, bytes, length); ASSERT_NE(asset, 0u); auto parameters = rdt_audio_default_parameters(); parameters.loop = true;
    constexpr unsigned occupied_voices = AUDIO_BUS_VOICES - 1;
    uint64_t last_voice = 0;
    for (unsigned i = 0; i < occupied_voices; i++) {
        last_voice = radiant_audio_source_start(&doc, asset, 0, &parameters, 0);
        ASSERT_NE(last_voice, 0u);
    }
    RootFrame roots(2); Rooted<Item> packet(roots, read_audio()), result(roots, ItemNull); RootedValueBuilder events(true);
    events.append(cue(packet.get(), "play", 100)); events.append(cue(packet.get(), "play", 100, 1)); EXPECT_TRUE(item_is_error(schedule(events.value.get())));
    result.set(read_audio()); ASSERT_FALSE(item_is_error(result.get())); EXPECT_EQ(cue_count(result.get(), "cue_pending"), 0u);
    EXPECT_EQ(ItemReader(item_attr(result.get(), "document_players").to_const()).asUInt64(), occupied_voices + 2);
    pcm(0, 0);
    ASSERT_FALSE(item_is_error(queue(packet.get(), "play", 17))); EXPECT_STREQ(radiant_audio_state(&doc, last_voice), "playing");
}
TEST_F(Scene3dAudioTest, InvalidBusPeersRejectSourceParametersAndRoutesBeforePublication) {
    auto* source = speaker(); attr(source, "bus", "effects");
    auto* effects = element("audio-bus", root); attr(effects, "id", "effects"); attr(effects, "smoothing", "0");
    auto* master = element("audio-bus", root); attr(master, "id", "master"); attr(master, "smoothing", "0");
    ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play"))); pcm(0, .5f);
    attr(source, "gain", ".25"); attr(effects, "gain", ".25");
    auto* cycle = element("audio-send", master); attr(cycle, "bus", "effects");
    EXPECT_TRUE(item_is_error(read_audio())); pcm(0, .5f);
    ASSERT_TRUE(master->remove_child(cycle)); doc.advance_mutation_epoch(); attr(source, "bus", "missing");
    EXPECT_TRUE(item_is_error(read_audio())); pcm(0, .5f);
    attr(source, "bus", "effects"); ASSERT_FALSE(item_is_error(read_audio())); pcm(0, .03125f);
}
TEST_F(Scene3dAudioTest, NamedBusSendsAndSoloPreserveIndependentSourceTransport) {
    auto* source = speaker(); attr(source, "bus", "effects");
    auto* effects = element("audio-bus", root); attr(effects, "id", "effects"); attr(effects, "smoothing", "0"); attr(effects, "solo", "true");
    auto* send = element("audio-send", effects); attr(send, "bus", "return"); attr(send, "gain", ".5");
    auto* returned = element("audio-bus", root); attr(returned, "id", "return"); attr(returned, "gain", ".5"); attr(returned, "smoothing", "0");
    auto* peer = speaker("peer"); attr(peer, "position", "-1 0 0");
    ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play"))); ASSERT_FALSE(item_is_error(transport("play", "peer")));
    pcm(0, .625f); attr(effects, "mute", "true"); radiant_audio_tick(&doc, 0); pcm(0, 0);
    attr(effects, "mute", "false"); attr(effects, "solo", "false"); ASSERT_FALSE(item_is_error(read_audio())); pcm(.5f, .625f);
    ASSERT_FALSE(item_is_error(transport("pause", "peer"))); pcm(0, .625f);
}
TEST_F(Scene3dAudioTest, DspTailKeepsDocumentFramesPendingAfterAnEndedSourceAndStopsOnReset) {
    auto* source = speaker(); attr(source, "bus", "effects"); attr(source, "loop", "false");
    auto* bus = element("audio-bus", root); attr(bus, "id", "effects"); attr(bus, "smoothing", "0");
    auto* delay = element("audio-effect", bus); attr(delay, "type", "delay"); attr(delay, "seconds", ".001"); attr(delay, "feedback", "0"); attr(delay, "wet", "1");
    ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play")));
    float samples[256 * 2]; ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), samples, 256));
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); ASSERT_FALSE(item_is_error(packet.get()));
    EXPECT_STREQ(source_row(packet.get()).get("state").asString()->chars, "ended"); EXPECT_TRUE(radiant_audio_frames_pending(&doc));
    ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), samples, 64));
    for (unsigned i = 0; i < 64; i++) EXPECT_NEAR(samples[i * 2 + 1], i < 48 ? .5 : 0, 1e-6);
    EXPECT_FALSE(radiant_audio_frames_pending(&doc));
    ASSERT_FALSE(item_is_error(transport("play"))); ASSERT_TRUE(audio_submix_render(radiant_document_submix(&doc), samples, 256));
    EXPECT_TRUE(radiant_audio_frames_pending(&doc)); ASSERT_TRUE(scene3d_seek(root, 0)); EXPECT_FALSE(radiant_audio_frames_pending(&doc));
}
TEST_F(Scene3dAudioTest, NamedRoutingPreservesIdentityAndGainAcrossTemplateAndContextRecovery) {
    auto configure = [&]() {
        auto* source = speaker(); attr(source, "bus", "effects"); auto* bus = element("audio-bus", root);
        attr(bus, "id", "effects"); attr(bus, "gain", ".25"); attr(bus, "smoothing", "0");
    };
    configure(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> before(roots, transport("play")), after(roots, ItemNull);
    ASSERT_FALSE(item_is_error(before.get())); pcm(0, .125f);
    auto* previous = root; create_scene_root(); attr(camera, "position", "0 0 0"); attr(camera, "target", "0 0 -1"); configure();
    scene3d_follow_rebuild(&doc, previous, root); doc.root = lam::up(root); doc.advance_mutation_epoch(); after.set(read_audio()); ASSERT_FALSE(item_is_error(after.get()));
    auto before_bus = ItemReader(item_attr(before.get(), "buses").to_const()).asArray().get(1).item();
    auto after_bus = ItemReader(item_attr(after.get(), "buses").to_const()).asArray().get(1).item();
    EXPECT_EQ(item_attr(before_bus, "identity").get_uint64(), item_attr(after_bus, "identity").get_uint64());
    EXPECT_EQ(source_row(before.get()).get("identity").asUInt64(), source_row(after.get()).get("identity").asUInt64());
    ASSERT_NE(snapshot(), nullptr); scene3d_context_lost(root); ASSERT_NE(snapshot(), nullptr); pcm(0, .125f);
}
TEST_F(Scene3dAudioTest, DistanceConesAndListenerOrientationUseWorldPoses) {
    auto* source = speaker(); attr(source, "position", "0 0 -2"); attr(source, "distance_model", "none");
    attr(source, "cone_inner", ".2"); attr(source, "cone_outer", "1"); attr(source, "cone_gain", ".25");
    ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play"))); pcm(.125f * sqrtf(.5f), .125f * sqrtf(.5f));
    attr(source, "rotation", "0 3.141592653589793 0"); ASSERT_FALSE(item_is_error(read_audio())); pcm(.5f * sqrtf(.5f), .5f * sqrtf(.5f));
    attr(source, "position", "1 0 0"); attr(source, "cone_gain", "1"); attr(camera, "target", "0 0 1");
    ASSERT_FALSE(item_is_error(read_audio())); pcm(.5f, 0);
    auto* listener = element("audio-listener", root); attr(listener, "id", "ear");
    attr(root, "audio_listener", "ear"); ASSERT_FALSE(item_is_error(read_audio())); pcm(0, .5f);
    attr(source, "distance_model", "linear"); attr(source, "ref_distance", "1"); attr(source, "max_distance", "3");
    attr(source, "position", "2 0 0"); ASSERT_FALSE(item_is_error(read_audio())); pcm(0, .25f);
}
TEST_F(Scene3dAudioTest, DopplerUsesConfiguredWorldUnitsAndClampsRadialSpeeds) {
    auto* source = speaker(); attr(source, "velocity", "-10 0 0");
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); ASSERT_FALSE(item_is_error(packet.get()));
    EXPECT_NEAR(source_row(packet.get()).get("pitch").asFloat(), 343.0 / 333, 1e-6);
    attr(camera, "audio_velocity", "10 0 0"); packet.set(read_audio());
    EXPECT_NEAR(source_row(packet.get()).get("pitch").asFloat(), 353.0 / 333, 1e-6);
    attr(root, "audio_speed_of_sound", "100"); packet.set(read_audio());
    EXPECT_NEAR(source_row(packet.get()).get("pitch").asFloat(), 110.0 / 90, 1e-6);
    attr(source, "velocity", "-1000000 0 0"); packet.set(read_audio()); EXPECT_DOUBLE_EQ(source_row(packet.get()).get("pitch").asFloat(), 8);
    attr(source, "doppler", "false"); packet.set(read_audio()); EXPECT_DOUBLE_EQ(source_row(packet.get()).get("pitch").asFloat(), 1);
}
TEST_F(Scene3dAudioTest, FractionalAnimationSamplesAndRepeatedReadsRetainVelocity) {
    speaker(); auto* config = element("physics", root); attr(config, "timestep", ".01");
    auto* track = layer_track("moving", "speaker.position", "1 0 0 11 0 0"); attr(track->parent->as_element(), "autoplay", "true");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr); auto* clock = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_advance(clock, .006)); RootFrame roots(1); Rooted<Item> packet(roots, read_audio());
    ASSERT_FALSE(item_is_error(packet.get())); EXPECT_NEAR(item_attr(packet.get(), "scene_time").get_double(), .006, 1e-12);
    auto source = source_row(packet.get()); EXPECT_NEAR(source.get("position").asArray().get(0).asFloat(), 1.06, 1e-6);
    EXPECT_NEAR(source.get("velocity").asArray().get(0).asFloat(), 10, 2e-5);
    EXPECT_NEAR(source.get("pitch").asFloat(), 343.0 / 353, 1e-6);
    uint64_t sequence; ASSERT_TRUE(scene3d_counter(ItemReader(item_attr(packet.get(), "sample_sequence").to_const()), &sequence));
    packet.set(read_audio()); EXPECT_EQ(item_attr(packet.get(), "sample_sequence").get_uint64(), sequence);
    ASSERT_TRUE(scene3d_runtime_advance(clock, .004)); packet.set(read_audio());
    EXPECT_NEAR(source_row(packet.get()).get("velocity").asArray().get(0).asFloat(), 10, 5e-5);
    ASSERT_FALSE(item_is_error(transport("teleport"))); ASSERT_TRUE(scene3d_runtime_advance(clock, .01)); packet.set(read_audio());
    EXPECT_DOUBLE_EQ(source_row(packet.get()).get("pitch").asFloat(), 1);
    ASSERT_TRUE(scene3d_runtime_advance(clock, .01)); packet.set(read_audio());
    EXPECT_NEAR(source_row(packet.get()).get("pitch").asFloat(), 343.0 / 353, 1e-6);
}
TEST_F(Scene3dAudioTest, ReplacementClipsKeepPlayingSamplesAndAccountForSharedOwners) {
    speaker(); RootFrame roots(2); Rooted<Item> first(roots, upload()), packet(roots, ItemNull); ASSERT_FALSE(item_is_error(first.get()));
    auto clips = ItemReader(item_attr(first.get(), "clips").to_const()).asArray(); uint64_t old;
    ASSERT_TRUE(scene3d_counter(AudioRow{clips.get(0).item()}.get("identity"), &old));
    ASSERT_FALSE(item_is_error(transport("play"))); pcm(0, .5f);
    packet.set(read_audio()); size_t shared_bytes = (size_t)item_attr(packet.get(), "document_bytes").get_uint64();
    ASSERT_FALSE(item_is_error(upload(old, 8192))); pcm(0, .5f);
    EXPECT_TRUE(item_is_error(upload(old, 0))); packet.set(read_audio());
    EXPECT_GT(item_attr(packet.get(), "document_bytes").get_uint64(), shared_bytes);
    ASSERT_FALSE(item_is_error(transport("play"))); pcm(0, .25f);
    packet.set(read_audio()); EXPECT_EQ(item_attr(packet.get(), "document_bytes").get_uint64(), shared_bytes);
    uint64_t current; ASSERT_TRUE(scene3d_counter(AudioRow{ItemReader(item_attr(packet.get(), "clips").to_const()).asArray().get(0).item()}.get("identity"), &current));
    EXPECT_TRUE(item_is_error(upload(current, 0, "tone", UploadMode::Malformed))); pcm(0, .25f);
}
TEST_F(Scene3dAudioTest, TransportPreservesCursorRejectsStaleTicketsAndReleasesOnSeek) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> packet(roots, transport("play")), paused(roots, ItemNull);
    ASSERT_FALSE(item_is_error(packet.get())); pcm(0, .5f, 16); paused.set(transport("pause")); ASSERT_FALSE(item_is_error(paused.get()));
    pcm(0, 0); double position = source_row(paused.get()).get("cursor").asFloat();
    packet.set(read_audio()); EXPECT_DOUBLE_EQ(source_row(packet.get()).get("cursor").asFloat(), position);
    EXPECT_TRUE(item_is_error(transport("play", "speaker", UINT64_MAX))); EXPECT_TRUE(item_is_error(transport("play", "speaker", 0, UINT64_MAX)));
    ASSERT_FALSE(item_is_error(transport("resume"))); pcm(0, .5f, 8); packet.set(read_audio());
    EXPECT_NEAR(source_row(packet.get()).get("cursor").asFloat(), position + 8.0 / AUDIO_BUS_RATE, 1e-12);
    ASSERT_TRUE(scene3d_seek(root, 0)); packet.set(read_audio()); EXPECT_STREQ(source_row(packet.get()).get("state").asString()->chars, "ready");
    EXPECT_EQ(item_attr(packet.get(), "document_players").get_uint64(), 1u); pcm(0, 0);
    ASSERT_FALSE(item_is_error(transport("play"))); pcm(0, .5f);
}
TEST_F(Scene3dAudioTest, InvalidDescriptionsPreserveOldAudioAndStillAllowStop) {
    auto* source = speaker(); ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play"))); pcm(0, .5f);
    RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); uint64_t identity, session;
    ASSERT_TRUE(scene3d_counter(source_row(packet.get()).get("identity"), &identity));
    ASSERT_TRUE(scene3d_counter(ItemReader(item_attr(packet.get(), "session").to_const()), &session));
    attr(source, "gain", "-1"); EXPECT_TRUE(item_is_error(read_audio())); pcm(0, .5f);
    RootedValueBuilder payload(RootedValueBuilder::DATA_MAP); ticket(&payload, session);
    payload.put("source", Item{.item=s2it(heap_create_name("speaker"))}); payload.put("identity", box_uint64_value(identity));
    payload.put("action", Item{.item=s2it(heap_create_name("stop"))}); ASSERT_FALSE(item_is_error(call_audio("audio_command", payload.value.get()))); pcm(0, 0);
    attr(source, "gain", "1"); ASSERT_FALSE(item_is_error(transport("play"))); pcm(0, .5f);
}
TEST_F(Scene3dAudioTest, DeviceRetirementAndDetachedSourcesReleaseNativeReaders) {
    use_device_output();
    auto* source = speaker(); ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play"))); pcm(0, .5f);
    audio_bus_retire_output(); RootFrame roots(1); Rooted<Item> packet(roots, read_audio());
    EXPECT_STREQ(source_row(packet.get()).get("state").asString()->chars, "error");
    ASSERT_FALSE(item_is_error(transport("play"))); pcm(0, .5f);
    ASSERT_TRUE(root->remove_child(source)); doc.advance_mutation_epoch(); radiant_audio_tick(&doc, 0);
    size_t players, bytes; ASSERT_TRUE(radiant_audio_usage(&doc, &players, &bytes)); EXPECT_EQ(players, 1u); pcm(0, 0);
    doc.root = nullptr; radiant_audio_tick(&doc, 0); ASSERT_TRUE(radiant_audio_usage(&doc, &players, &bytes)); EXPECT_EQ(players, 0u);
}
TEST_F(Scene3dAudioTest, PhysicsVelocityUnitsSurviveTimestepsAndPresentationDensity) {
    auto* settings = element("physics", root); attr(settings, "timestep", ".01"); attr(settings, "gravity", "0 0 0"); attr(settings, "state", "playing");
    auto* body = element("rigid-body", root); attr(body, "id", "body"); attr(body, "type", "kinematic-velocity"); attr(body, "linear-velocity", "10 0 0");
    auto* shape = element("collider", body); attr(shape, "id", "shape"); attr(shape, "shape", "sphere");
    speaker("speaker", body); RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); ASSERT_FALSE(item_is_error(packet.get()));
    auto* clock = scene3d_runtime(root);
    for (unsigned i = 0; i < 4; i++) {
        ASSERT_TRUE(scene3d_runtime_advance(clock, .01)); packet.set(read_audio());
        EXPECT_NEAR(source_row(packet.get()).get("velocity").asArray().get(0).asFloat(), 10, 3e-5);
        EXPECT_NEAR(source_row(packet.get()).get("pitch").asFloat(), 343.0 / 353, 1e-6);
        ASSERT_TRUE(scene3d_runtime_advance(clock, 0)); packet.set(read_audio());
        EXPECT_NEAR(source_row(packet.get()).get("velocity").asArray().get(0).asFloat(), 10, 3e-5);
    }
    attr(settings, "timestep", ".02"); packet.set(read_audio()); ASSERT_FALSE(item_is_error(packet.get()));
    ASSERT_TRUE(scene3d_runtime_advance(clock, .04)); packet.set(read_audio());
    EXPECT_NEAR(source_row(packet.get()).get("velocity").asArray().get(0).asFloat(), 10, 3e-5);
    EXPECT_NEAR(source_row(packet.get()).get("pitch").asFloat(), 343.0 / 353, 1e-6);
}
TEST_F(Scene3dAudioTest, TemplateAndGraphicsRecoveryPreserveCursorsAndNativeIdentities) {
    speaker(); ASSERT_FALSE(item_is_error(upload())); RootFrame roots(2); Rooted<Item> before(roots, transport("play")), after(roots, ItemNull);
    ASSERT_FALSE(item_is_error(before.get())); pcm(0, .5f, 16); before.set(read_audio());
    auto* previous = root; create_scene_root(); attr(camera, "position", "0 0 0"); attr(camera, "target", "0 0 -1"); speaker();
    scene3d_follow_rebuild(&doc, previous, root); doc.root = lam::up(root); doc.advance_mutation_epoch(); after.set(read_audio());
    ASSERT_FALSE(item_is_error(after.get()));
    EXPECT_EQ(item_attr(before.get(), "session").get_uint64(), item_attr(after.get(), "session").get_uint64());
    EXPECT_EQ(source_row(before.get()).get("identity").asUInt64(), source_row(after.get()).get("identity").asUInt64());
    EXPECT_DOUBLE_EQ(source_row(before.get()).get("cursor").asFloat(), source_row(after.get()).get("cursor").asFloat());
    pcm(0, .5f); ASSERT_NE(snapshot(), nullptr); scene3d_context_lost(root); ASSERT_NE(snapshot(), nullptr); pcm(0, .5f);
    after.set(read_audio()); EXPECT_STREQ(source_row(after.get()).get("state").asString()->chars, "playing");
}
TEST_F(Scene3dAudioTest, NativeClipAndSourceCapsRejectOverflowWithoutDiscardingOwnedAudio) {
    auto* source = speaker(); ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play")));
    for (unsigned i = 1; i < AUDIO_SCENE_CLIPS; i++) {
        // each native call owns its receipt until the next activation.
        RootFrame activation(1, RootFrameLifetime::ACTIVATION);
        Rooted<Item> added(activation, ItemNull);
        char id[32]; snprintf(id, sizeof(id), "clip%u", i);
        added.set(upload(0, 8192, id, UploadMode::Receipt));
        ASSERT_FALSE(item_is_error(added.get()))
            << id << ": " << (it2err(added.get()) ? it2err(added.get())->message : "unallocated error");
        ASSERT_TRUE(AudioRow{added.get()}.get("id").isString());
        EXPECT_STREQ(AudioRow{added.get()}.get("id").asString()->chars, id);
        EXPECT_TRUE(AudioRow{added.get()}.get("available").asBool());
    }
    EXPECT_TRUE(item_is_error(upload(0, 0, "overflow"))); pcm(0, .5f);
    for (unsigned i = 1; i < AUDIO_SCENE_SOURCES; i++) {
        char id[32]; snprintf(id, sizeof(id), "source%u", i);
        speaker(id);
    }
    ASSERT_FALSE(item_is_error(read_audio())); auto* overflow = speaker("overflow"); EXPECT_TRUE(item_is_error(read_audio())); pcm(0, .5f);
    ASSERT_TRUE(root->remove_child(overflow)); doc.advance_mutation_epoch(); ASSERT_FALSE(item_is_error(read_audio()));
    attr(source, "id", "renamed"); RootFrame roots(1); Rooted<Item> packet(roots, read_audio()); ASSERT_FALSE(item_is_error(packet.get()));
    EXPECT_EQ(ItemReader(item_attr(packet.get(), "clips").to_const()).asArray().length(), AUDIO_SCENE_CLIPS);
    EXPECT_STREQ(source_row(packet.get()).get("state").asString()->chars, "ready"); pcm(0, 0);
}
TEST_F(Scene3dAudioTest, NetworkActivationUsesAuthoredGainEvenForDistantSources) {
    Url* local = doc.url; doc.url = lam::own(url_parse("https://example.test/scene"));
    auto* source = speaker(); attr(source, "distance_model", "linear"); attr(source, "max_distance", "3"); attr(source, "position", "1000 0 0");
    attr(source, "gain", "0"); ASSERT_FALSE(item_is_error(upload())); ASSERT_FALSE(item_is_error(transport("play"))); pcm(0, 0);
    attr(source, "gain", "1"); EXPECT_TRUE(item_is_error(read_audio())); pcm(0, 0);
    radiant_audio_note_activation(&doc); attr(source, "position", "1 0 0"); ASSERT_FALSE(item_is_error(read_audio())); pcm(0, .5f);
    ASSERT_FALSE(item_is_error(transport("pause"))); ASSERT_FALSE(item_is_error(transport("resume"))); pcm(0, .5f);
    url_destroy(doc.url); doc.url = lam::own(local);
}
TEST_F(Scene3dAudioTest, DroppingMasterClipKeepsActiveSourceUntilItsExplicitStop) {
    speaker(); RootFrame roots(1); Rooted<Item> packet(roots, upload()); ASSERT_FALSE(item_is_error(packet.get()));
    uint64_t identity; ASSERT_TRUE(scene3d_counter(AudioRow{ItemReader(item_attr(packet.get(), "clips").to_const()).asArray().get(0).item()}.get("identity"), &identity));
    ASSERT_FALSE(item_is_error(transport("play"))); RootedValueBuilder payload(RootedValueBuilder::DATA_MAP); ticket(&payload);
    payload.put("id", Item{.item=s2it(heap_create_name("tone"))}); payload.put("identity", box_uint64_value(identity));
    packet.set(call_audio("audio_clip_drop", payload.value.get())); ASSERT_FALSE(item_is_error(packet.get()));
    EXPECT_FALSE(source_row(packet.get()).get("available").asBool()); pcm(0, .5f);
    EXPECT_TRUE(item_is_error(transport("play"))); ASSERT_FALSE(item_is_error(transport("stop"))); pcm(0, 0);
    size_t players, bytes; ASSERT_TRUE(radiant_audio_usage(&doc, &players, &bytes)); EXPECT_EQ(players, 0u); EXPECT_EQ(bytes, 0u);
}

void Scene3dTest::check_particle_spawn_maximum(bool gpu) {
    particle_clock(); auto *emitter=particle_emitter(); attr(emitter,"backend",gpu?"gpu":"cpu");
    attr(emitter,"emitting","false"); attr(emitter,"capacity","16384"); particle_trail(emitter,"63");
    particle_curve(emitter,"particle-size-curve","0 1","0 0");
    ParticleSpawnTestRequest request={emitter,4096,8,{},{},false};
    for (unsigned i=0;i<4;i++) {
        ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1)));
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),1));
    }
    auto *owner=scene3d_particles(root); Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(owner,emitter,&view));
    EXPECT_EQ(view.live,16384u); EXPECT_EQ(view.gpu_readbacks,0u);
    ASSERT_NE(snapshot(),nullptr); scene3d_context_lost(root); ASSERT_NE(snapshot(),nullptr);
    Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner,emitter,16383,&sample));
    EXPECT_EQ(sample.depth,8u); EXPECT_EQ(sample.sequence,16383u);
    Scene3dParticleTrailPoint points[64]; unsigned count;
    ASSERT_TRUE(scene3d_particles_trail_samples(owner,emitter,16383,points,&count)); EXPECT_EQ(count,1u);
}
TEST_F(Scene3dAgentTest, ParticlesCpuSpawnCommandsReachMaximumStorageWithTrailsAndGraphicsRecovery) { check_particle_spawn_maximum(false); }
TEST_F(Scene3dAgentTest, ParticlesGpuSpawnCommandsReachMaximumStorageWithTrailsAndGraphicsRecovery) { check_particle_spawn_maximum(true); }

TEST_F(Scene3dAgentTest, ParticlesCpuSpawnCommandsUseLocalOriginsAndAddedVelocity) { check_particle_spawn_space(false,false); }

TEST_F(Scene3dAgentTest, ParticlesGpuSpawnCommandsUseLocalOriginsAndAddedVelocity) { check_particle_spawn_space(true,false); }

TEST_F(Scene3dAgentTest, ParticlesCpuSpawnCommandsUseWorldOriginsAndAddedVelocity) { check_particle_spawn_space(false,true); }

TEST_F(Scene3dAgentTest, ParticlesGpuSpawnCommandsUseWorldOriginsAndAddedVelocity) { check_particle_spawn_space(true,true); }

TEST_F(Scene3dAgentTest, ParticlesSpawnCommandsRejectCombinedAuthoredAndExplicitTickWorkAtomically) {
    particle_clock(); auto *emitter=particle_emitter(); attr(emitter,"capacity","16384"); attr(emitter,"burst","4090");
    ParticleSpawnTestRequest request={emitter,7,0,{},{},false};
    ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1))); auto *runtime=scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime,1)); Scene3dRuntimeStats clock;
    ASSERT_TRUE(scene3d_runtime_stats(runtime,&clock)); EXPECT_EQ(clock.commands_rejected,1u); EXPECT_FALSE(clock.last_command_applied);
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root),emitter,&view));
    EXPECT_EQ(view.live,4090u); EXPECT_EQ(view.sequence,4090u);
    request.count=6; ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1)));
    ASSERT_TRUE(scene3d_runtime_step(runtime,1)); ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root),emitter,&view));
    EXPECT_EQ(view.live,4096u); EXPECT_EQ(view.sequence,4096u);
}

TEST_F(Scene3dAgentTest, ParticlesSpawnCommandsPreservePerRequestOrderAndCapacityPolicies) {
    particle_clock(); DomElement *emitters[2];
    for (unsigned i=0;i<2;i++) {
        emitters[i]=particle_emitter(i?"recycle":"drop"); attr(emitters[i],"capacity","2"); attr(emitters[i],"emitting","false");
        attr(emitters[i],"overflow",i?"recycle-oldest":"drop-new");
    }
    ParticleSpawnTestRequest requests[]={{emitters[0],2,1,{1,0,0},{},true},{emitters[0],2,2,{2,0,0},{},true},
        {emitters[1],2,1,{1,0,0},{},true},{emitters[1],2,2,{2,0,0},{},true}};
    ASSERT_FALSE(item_is_error(particle_spawn_batch(requests,4))); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),1));
    auto *owner=scene3d_particles(root);
    for (unsigned i=0;i<2;i++) {
        Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(owner,emitters[i],&view)); EXPECT_EQ(view.sequence,4u);
        EXPECT_EQ(view.live,2u); EXPECT_EQ(i?view.recycled:view.dropped,2u);
        Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner,emitters[i],0,&sample));
        EXPECT_EQ(sample.sequence,i?2u:0u); EXPECT_EQ(sample.depth,i?2u:1u); EXPECT_FLOAT_EQ(sample.position.x,i?2.f:1.f);
    }
}

TEST_F(Scene3dAgentTest, ParticlesSpawnCommandsValidateDepthCountAndBatchAtomicityBeforeSubmission) {
    particle_clock(); auto *emitter=particle_emitter(); attr(emitter,"emitting","false");
    ParticleSpawnTestRequest requests[]={{emitter,1,0,{},{},false},{emitter,1,9,{},{},false}};
    EXPECT_TRUE(item_is_error(particle_spawn_batch(requests,2))); Scene3dRuntimeStats clock;
    ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root),&clock)); EXPECT_EQ(clock.pending_commands,0u); EXPECT_EQ(clock.command_sequence,0u);
    requests[1].depth=8; requests[1].count=0; EXPECT_TRUE(item_is_error(particle_spawn_batch(requests,2)));
    requests[1].count=4096; EXPECT_TRUE(item_is_error(particle_spawn_batch(requests,2)));
    requests[1].count=1; requests[1].velocity={INFINITY,0,0}; EXPECT_TRUE(item_is_error(particle_spawn_batch(requests,2)));
    requests[1].velocity={}; requests[1].rotation={0,2e6f,0}; requests[1].rotated=true; EXPECT_TRUE(item_is_error(particle_spawn_batch(requests,2)));
    requests[1].rotation={NAN,0,0}; EXPECT_TRUE(item_is_error(particle_spawn_batch(requests,2)));
    requests[1].rotated=false; ASSERT_FALSE(item_is_error(particle_spawn_batch(requests,2)));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),1)); Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(scene3d_particles(root),emitter,1,&sample)); EXPECT_EQ(sample.depth,8u);
}

TEST_F(Scene3dAgentTest, ParticlesSpawnCommandsClearQueuedRequestsOnSourceEditsAndAuthoredReplay) {
    particle_clock(); auto *emitter=particle_emitter(); attr(emitter,"emitting","false");
    ParticleSpawnTestRequest request={emitter,2,1,{},{},false};
    ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1))); auto *runtime=scene3d_runtime(root);
    Scene3dRuntimeStats stale; ASSERT_TRUE(scene3d_runtime_stats(runtime,&stale));
    attr(emitter,"gravity","0 1 0"); ASSERT_NE(scene3d_prepare_animations(root),nullptr);
    Scene3dRuntimeStats after; ASSERT_TRUE(scene3d_runtime_stats(runtime,&after)); EXPECT_EQ(after.pending_commands,0u); EXPECT_EQ(after.commands_rejected,1u);
    EXPECT_TRUE(item_is_error(particle_spawn_batch(&request,1,2,2,&stale)));
    ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1))); ASSERT_TRUE(scene3d_runtime_step(runtime,1));
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root),emitter,&view)); EXPECT_EQ(view.live,2u);
    auto identity=view.identity; ASSERT_TRUE(scene3d_seek(root,1));
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root),emitter,&view)); EXPECT_EQ(view.live,0u); EXPECT_EQ(view.identity,identity);
}

TEST_F(Scene3dAgentTest, ParticlesSpawnCommandsWakeAnOtherwiseIdleAutomaticClockWithoutUnpausingIt) {
    particle_clock(); auto *emitter=particle_emitter(); attr(emitter,"emitting","false");
    ASSERT_NE(scene3d_prepare_animations(root),nullptr);
    ASSERT_TRUE(scene3d_runtime_pause(scene3d_runtime(root),true));
    ParticleSpawnTestRequest request={emitter,1,1,{},{},false};
    ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1,0,2))); auto *runtime=scene3d_runtime(root);
    Scene3dRuntimeStats clock; ASSERT_TRUE(scene3d_runtime_stats(runtime,&clock)); EXPECT_TRUE(clock.paused);
    ASSERT_TRUE(scene3d_runtime_advance(runtime,.2)); ASSERT_TRUE(scene3d_runtime_stats(runtime,&clock)); EXPECT_EQ(clock.ticks,0u);
    ASSERT_TRUE(scene3d_runtime_pause(runtime,false)); ASSERT_TRUE(scene3d_runtime_advance(runtime,.1));
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root),emitter,&view)); EXPECT_EQ(view.live,0u);
    ASSERT_TRUE(scene3d_runtime_advance(runtime,.1));
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root),emitter,&view)); EXPECT_EQ(view.live,1u);
}
TEST_F(Scene3dAgentTest, ParticlesSpawnCommandsShareTicketOrderingStaleAndQueueCapacityRules) {
    particle_clock(); auto *emitter=particle_emitter(); attr(emitter,"emitting","false");
    ParticleSpawnTestRequest request={emitter,1,0,{1,0,0},{},true};
    ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1,1,2)));
    EXPECT_TRUE(item_is_error(particle_spawn_batch(&request,1,1,3)));
    EXPECT_TRUE(item_is_error(particle_spawn_batch(&request,1,2,100001)));
    auto *runtime=scene3d_runtime(root); Scene3dRuntimeStats foreign; ASSERT_TRUE(scene3d_runtime_stats(runtime,&foreign)); foreign.session++;
    EXPECT_TRUE(item_is_error(particle_spawn_batch(&request,1,2,3,&foreign)));
    request.position.x=2; ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1,2,1)));
    ASSERT_TRUE(scene3d_runtime_step(runtime,2)); auto *owner=scene3d_particles(root); Scene3dParticleSample sample;
    ASSERT_TRUE(scene3d_particles_sample(owner,emitter,0,&sample)); EXPECT_FLOAT_EQ(sample.position.x,2);
    ASSERT_TRUE(scene3d_particles_sample(owner,emitter,1,&sample)); EXPECT_FLOAT_EQ(sample.position.x,1);
    EXPECT_TRUE(item_is_error(particle_spawn_batch(&request,1,3,2)));
    for (unsigned i=0;i<SCENE3D_COMMAND_BATCH_LIMIT;i++) ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1,0,4+i)));
    EXPECT_TRUE(item_is_error(particle_spawn_batch(&request,1,0,100)));
}
TEST_F(Scene3dAgentTest, ParticlesSpawnCommandsBoundDueRecordsAcrossBatchesAndKeepAcceptedRequests) {
    particle_clock(); auto *emitter=particle_emitter(); attr(emitter,"emitting","false"); attr(emitter,"capacity","256");
    ParticleSpawnTestRequest requests[128]; for (auto &request:requests) request={emitter,1,0,{},{},false};
    ASSERT_FALSE(item_is_error(particle_spawn_batch(requests,64))); ASSERT_FALSE(item_is_error(particle_spawn_batch(requests,64)));
    ASSERT_FALSE(item_is_error(particle_spawn_batch(requests,1))); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),1));
    Scene3dRuntimeStats clock; ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root),&clock));
    EXPECT_EQ(clock.commands_applied,2u); EXPECT_EQ(clock.commands_rejected,1u);
    Scene3dEmitterView view; ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root),emitter,&view)); EXPECT_EQ(view.live,128u);
}
TEST_F(Scene3dAgentTest, ParticlesSpawnCommandsKeepBirthsAndTrailsUnpublishedWhenAPeerFails) {
    particle_clock(); auto *emitter=particle_emitter(); attr(emitter,"emitting","false"); particle_trail(emitter);
    auto *peer=particle_emitter("peer"); attr(peer,"backend","gpu"); attr(peer,"velocity","3e38 0 0"); attr(peer,"gravity","3e38 0 0");
    ASSERT_NE(scene3d_prepare_animations(root),nullptr); auto *runtime=scene3d_runtime(root); ASSERT_TRUE(scene3d_runtime_step(runtime,2));
    ParticleSpawnTestRequest request={emitter,3,2,{},{},false}; ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1)));
    EXPECT_FALSE(scene3d_runtime_step(runtime,1)); Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root),emitter,&view)); EXPECT_EQ(view.live,0u); EXPECT_EQ(view.sequence,0u);
    RootFrame roots(1); Rooted<Item> packet(roots,scene3d_particles_snapshot(scene3d_particles(root)));
    EXPECT_EQ(ItemReader(item_attr(packet.get(),"pending_spawn_count").to_const()).asUInt64(),3u);
    Scene3dRuntimeStats clock; ASSERT_TRUE(scene3d_runtime_stats(runtime,&clock)); EXPECT_TRUE(clock.faulted); EXPECT_TRUE(clock.last_command_applied);
    ASSERT_TRUE(scene3d_seek(root,2)); packet.set(scene3d_particles_snapshot(scene3d_particles(root)));
    EXPECT_EQ(ItemReader(item_attr(packet.get(),"pending_spawn_count").to_const()).asUInt64(),0u);
    ASSERT_TRUE(scene3d_particles_view(scene3d_particles(root),emitter,&view)); EXPECT_EQ(view.live,0u);
}
TEST_F(Scene3dAgentTest, ParticlesSpawnCommandsPreserveQueuedIdentityAcrossEquivalentTemplatesAndGraphicsLoss) {
    particle_clock(); auto *emitter=particle_emitter(); attr(emitter,"emitting","false"); attr(emitter,"backend","gpu");
    ParticleSpawnTestRequest request={emitter,2,4,{.5f,0,0},{1,0,0},true};
    ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1,0,2))); auto *owner=scene3d_particles(root);
    Scene3dEmitterView before,after; ASSERT_TRUE(scene3d_particles_view(owner,emitter,&before));
    auto *previous=root; create_scene_root(); particle_clock(); emitter=particle_emitter(); attr(emitter,"emitting","false"); attr(emitter,"backend","gpu");
    scene3d_follow_rebuild(&doc,previous,root); doc.root=lam::up(root); doc.advance_mutation_epoch();
    ASSERT_NE(scene3d_prepare_animations(root),nullptr); ASSERT_EQ(scene3d_particles(root),owner);
    ASSERT_TRUE(scene3d_particles_view(owner,emitter,&after)); EXPECT_EQ(before.identity,after.identity);
    scene3d_context_lost(root); ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),2));
    ASSERT_TRUE(scene3d_particles_view(owner,emitter,&after)); EXPECT_EQ(after.live,2u);
    Scene3dParticleSample sample; ASSERT_TRUE(scene3d_particles_sample(owner,emitter,0,&sample)); EXPECT_EQ(sample.depth,4u); EXPECT_NEAR(sample.position.x,.5,2e-6);
}
TEST_F(Scene3dAgentTest, ParticlesSpawnCommandsPropagateDepthIntoCopiedCpuContactBatches) {
    auto stage=particle_collision_stage("kill"); attr(stage.emitter,"emitting","false");
    ParticleSpawnTestRequest request={stage.emitter,1,5,{},{},false}; ASSERT_FALSE(item_is_error(particle_spawn_batch(&request,1)));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),2));
    RootFrame roots(1); Rooted<Item> packet(roots,agent_command(R"({"operation":"particle_events_read"})")); ASSERT_FALSE(item_is_error(packet.get()));
    auto emitter=item_attr(packet.get(),"emitters").array->items[0]; auto event=item_attr(emitter,"events").array->items[0];
    EXPECT_EQ(ItemReader(item_attr(event,"depth").to_const()).asUInt64(),5u);
}

TEST_F(Scene3dAgentTest, ParticlesCpuSceneCollisionCopiesContactBatchesAndAcknowledgesOnlyAValidPrefix) {
    auto stage = particle_collision_stage("kill");
    attr(stage.emitter, "burst", "2");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    RootFrame roots(2);
    Rooted<Item> before(roots, agent_command(R"({"operation":"particle_events_read","emitter":"sparks","limit":1})"));
    ASSERT_FALSE(item_is_error(before.get()));
    auto emitters = ItemReader(item_attr(before.get(), "emitters").to_const()).asArray();
    ASSERT_EQ(emitters.length(), 1);
    Item emitter = emitters.get(0).item();
    EXPECT_EQ(it2u(item_attr(emitter, "pending")), 2u);
    EXPECT_TRUE(ItemReader(item_attr(emitter, "truncated").to_const()).asBool());
    auto events = ItemReader(item_attr(emitter, "events").to_const()).asArray();
    ASSERT_EQ(events.length(), 1);
    Item event = events.get(0).item();
    EXPECT_EQ(it2u(item_attr(event, "sequence")), 1u);
    EXPECT_EQ(it2u(item_attr(event, "tick")), 2u);
    EXPECT_NEAR(ItemReader(item_attr(event, "normal").to_const()).asArray().get(1).asFloat(), 1, 1e-6);
    Scene3dRuntimeStats clock;
    ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root), &clock));
    char command[256];
    snprintf(
        command, sizeof(command),
        R"({"operation":"particle_events_ack","emitter":"sparks","through":1,"session":"%llu","generation":"%llu"})",
        (unsigned long long)clock.session, (unsigned long long)clock.generation);
    Rooted<Item> acknowledged(roots, agent_command(command));
    ASSERT_FALSE(item_is_error(acknowledged.get()));
    EXPECT_EQ(it2u(item_attr(acknowledged.get(), "pending")), 1u);
    // the earlier packet owns its vectors and queue metadata across native acknowledgement.
    EXPECT_EQ(it2u(item_attr(emitter, "pending")), 2u);
    auto current = agent_command(R"({"operation":"particle_events_read","emitter":"sparks"})");
    EXPECT_EQ(it2u(item_attr(ItemReader(item_attr(current, "emitters").to_const()).asArray().get(0).item(), "through")),
              2u);
    attr(stage.emitter, "seed", "1");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    EXPECT_TRUE(item_is_error(agent_command(command)));
}

TEST_F(Scene3dAgentTest, ParticlesContactsRetainCopiedHistoryAcrossTemplateContextAndCompatibleEdits) {
    auto stage = particle_collision_stage("kill");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    auto *owner = scene3d_particles(root);
    Scene3dEmitterView view;
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    ASSERT_EQ(view.pending_events, 1u);
    RootFrame roots(1);
    Rooted<Item> packet(roots, agent_command(R"({"operation":"particle_events_read"})"));
    ASSERT_FALSE(item_is_error(packet.get()));
    Item row = ItemReader(item_attr(packet.get(), "emitters").to_const()).asArray().get(0).item();
    Item event = ItemReader(item_attr(row, "events").to_const()).asArray().get(0).item();
    auto world = it2u(item_attr(event, "world_identity"));
    EXPECT_NEAR(ItemReader(item_attr(event, "fraction").to_const()).asFloat(), .475, 1e-7);
    ASSERT_NE(snapshot(), nullptr);
    scene3d_context_lost(root);
    ASSERT_NE(snapshot(), nullptr);
    auto *previous = root;
    create_scene_root();
    stage = particle_collision_stage("kill");
    scene3d_follow_rebuild(&doc, previous, root);
    doc.root = lam::up(root);
    mutated();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    EXPECT_EQ(scene3d_particles(root), owner);
    attr(stage.emitter, "rate", "10");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    EXPECT_EQ(view.pending_events, 1u);
    EXPECT_NEAR(view.time, .2, 1e-12);
    packet.set(agent_command(R"({"operation":"particle_events_read"})"));
    ASSERT_FALSE(item_is_error(packet.get()));
    row = ItemReader(item_attr(packet.get(), "emitters").to_const()).asArray().get(0).item();
    event = ItemReader(item_attr(row, "events").to_const()).asArray().get(0).item();
    EXPECT_EQ(it2u(item_attr(event, "world_identity")), world);
    EXPECT_EQ(it2u(item_attr(event, "tick")), 2u);
    MarkBuilder commands(doc.input);
    Item reset = commands.map().put("operation", "reset").final();
    ASSERT_FALSE(item_is_error(scene3d_physics_control(root, reset)));
    ASSERT_TRUE(scene3d_particles_view(owner, stage.emitter, &view));
    EXPECT_EQ(view.pending_events, 0u);
    EXPECT_EQ(view.live, 0u);
    EXPECT_EQ(view.time, 0);
}

TEST_F(Scene3dAgentTest, CountersAcceptExactGuestBigIntsWithoutWrapping) {
    RootFrame roots(1);
    Rooted<Item> value(roots, bigint_from_uint64(UINT64_MAX));
    uint64_t counter = 0;
    ASSERT_TRUE(scene3d_counter(ItemReader(value.get().to_const()), &counter));
    EXPECT_EQ(counter, UINT64_MAX);
    value.set(bigint_from_int64(0));
    ASSERT_TRUE(scene3d_counter(ItemReader(value.get().to_const()), &counter));
    EXPECT_EQ(counter, 0u);
    value.set(bigint_from_int64(-1));
    EXPECT_FALSE(scene3d_counter(ItemReader(value.get().to_const()), &counter));
    value.set(bigint_from_string("18446744073709551616", 20));
    EXPECT_FALSE(scene3d_counter(ItemReader(value.get().to_const()), &counter));
}

TEST_F(Scene3dAgentTest, TrackMappingRetainsMixedRootPlaybackAndNativeMasksWhenDeclarationsReorder) {
    auto stage = root_motion_stage(false);
    root_turn(stage);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"mask","channel":0,"value":0.25)", 1, 10)));
    ASSERT_TRUE(scene3d_runtime_step(runtime, 10));
    auto identity = scene3d_animation_action(state, "walk")->identity;
    Scene3dRootMotion before = {};
    DomElement* source = nullptr;
    ASSERT_TRUE(scene3d_animation_root_motion(state, "hips", &source, &before));
    EXPECT_NEAR(before.translation.total[0], .185, 1e-12);
    auto* clip = stage.track->parent->as_element();
    ASSERT_TRUE(clip->remove_child(stage.track));
    ASSERT_TRUE(clip->append_child(stage.track));
    mutated();
    ASSERT_EQ(scene3d_prepare_animations(root), state) << scene3d_diagnostic(root);
    auto* action = scene3d_animation_action(state, "walk");
    EXPECT_EQ(action->identity, identity);
    EXPECT_NEAR(action->time, .1, 1e-12);
    Scene3dRootMotion after = {};
    ASSERT_TRUE(scene3d_animation_root_motion(state, "hips", &source, &after));
    EXPECT_EQ(after.translation.epoch, before.translation.epoch);
    EXPECT_DOUBLE_EQ(after.translation.total[0], before.translation.total[0]);
    EXPECT_NEAR(after.rotation.total[1], before.rotation.total[1], 1e-12);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_animation_root_motion(state, "hips", &source, &after));
    EXPECT_NEAR(after.translation.total[0], .190, 1e-12);
    EXPECT_NEAR(action->time, .11, 1e-12);
}

TEST_F(Scene3dAgentTest, TrackMappingPreservesRepeatedTargetOccurrencesAndDiscreteTypesAndHonorsAuthorEdits) {
    auto* object = element("group", root);
    attr(object, "id", "thing");
    auto* first = layer_track("pose", "thing.position", "0 0 0 1 0 0");
    auto* clip = first->parent->as_element();
    attr(clip, "autoplay", "true");
    auto* visible = element("keyframe-track", clip);
    attr(visible, "path", "thing.visible");
    attr(visible, "times", "0 .5 1");
    attr(visible, "values", "false true false");
    auto* repeated = element("keyframe-track", clip);
    attr(repeated, "path", "thing.position");
    attr(repeated, "times", "0 1");
    attr(repeated, "values", "10 0 0 12 0 0");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* action = scene3d_animation_action(state, "pose");
    uint64_t identity = action->identity;
    char commands[512];
    snprintf(commands, sizeof(commands),
             "[{\"clip\":\"pose\",\"identity\":\"%llu\",\"op\":\"mask\",\"channel\":0,\"value\":0.25},"
             "{\"clip\":\"pose\",\"identity\":\"%llu\",\"op\":\"mask\",\"channel\":2,\"value\":0.75}]",
             (unsigned long long)identity, (unsigned long long)identity);
    ASSERT_FALSE(item_is_error(animation_batch(commands, 1, 1)));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 60));
    AnimationValue value = {};
    ASSERT_TRUE(scene3d_animation_value(state, object, "position", &value));
    EXPECT_NEAR(value.numbers[0], 8.375, 1e-11);
    ASSERT_TRUE(clip->remove_child(first));
    ASSERT_TRUE(clip->remove_child(repeated));
    ASSERT_TRUE(clip->append_child(first));
    ASSERT_TRUE(clip->append_child(repeated));
    mutated();
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    action = scene3d_animation_action(state, "pose");
    EXPECT_EQ(action->identity, identity);
    EXPECT_NEAR(action->time, .5, 1e-12);
    ASSERT_TRUE(scene3d_animation_value(state, object, "position", &value));
    EXPECT_NEAR(value.numbers[0], 8.375, 1e-11);
    ASSERT_TRUE(scene3d_animation_value(state, object, "visible", &value));
    EXPECT_EQ(value.type, ANIMATION_BOOLEAN);
    EXPECT_DOUBLE_EQ(value.numbers[0], 1);
    attr(first, "weight", ".5");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    ASSERT_TRUE(scene3d_animation_value(state, object, "position", &value));
    EXPECT_NEAR(value.numbers[0], 6.8, 1e-11);
}

TEST_F(Scene3dAgentTest, TrackMappingKeepsCompletedControllerHandoffsAndPhysicalRootConsumption) {
    auto stage = root_motion_stage(false);
    root_turn(stage);
    auto* walk = stage.track->parent->as_element();
    attr(walk, "autoplay", "false");
    auto* idle = layer_track("idle", "hips.position", "0 0 0 0 0 0");
    attr(idle, "root-motion", "true");
    auto* controller = element("motion-controller", root);
    attr(controller, "id", "motion");
    attr(controller, "fade", "0");
    auto* walking = element("motion-state", controller);
    attr(walking, "name", "walking");
    attr(walking, "clip", "walk");
    attr(walking, "loop", "once");
    attr(walking, "next", "resting");
    auto* resting = element("motion-state", controller);
    attr(resting, "name", "resting");
    attr(resting, "clip", "idle");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 150));
    auto* action = scene3d_animation_action(state, "idle");
    uint64_t identity = action->identity;
    EXPECT_NEAR(action->time, .5, 1e-12);
    EXPECT_TRUE(action->active);
    Scene3dMatrix before = {}, after = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &before));
    ASSERT_TRUE(walk->remove_child(stage.track));
    ASSERT_TRUE(walk->append_child(stage.track));
    mutated();
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    action = scene3d_animation_action(state, "idle");
    EXPECT_EQ(action->identity, identity);
    EXPECT_TRUE(action->active);
    EXPECT_NEAR(action->time, .5, 1e-12);
    EXPECT_FALSE(scene3d_animation_action(state, "walk")->active);
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &after));
    for (unsigned c = 0; c < 16; c++) {
        EXPECT_FLOAT_EQ(after.v[c], before.v[c]);
    }
}

TEST_F(Scene3dAgentTest, TrackMappingCommandsAcceptExactNumericChannelIndicesAndRejectFractionsAndOverflow) {
    auto stage = root_motion_stage(false);
    root_turn(stage);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"mask","channel":0.0,"value":0.25)", 1, 1)));
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    const char* invalid[] = {"0.5", "-1.0", "2.0", "1e300", "false", "null", "\"0.5\""};
    for (const char* index : invalid) {
        char fields[192];
        snprintf(fields, sizeof(fields), "\"op\":\"mask\",\"channel\":%s,\"value\":0.5", index);
        EXPECT_TRUE(item_is_error(animation_command("walk", fields, 2, 2))) << index;
    }
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"mask","channel":1.0,"value":0.5)", 2, 2)));
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    Scene3dRootMotion motion = {};
    DomElement* source = nullptr;
    ASSERT_TRUE(scene3d_animation_root_motion(scene3d_animations(root), "hips", &source, &motion));
    EXPECT_NEAR(motion.translation.total[0], .010, 1e-12);
    EXPECT_NEAR(motion.rotation.total[1], sin(acos(-1.0) * .00375), 1e-12);
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.commands_applied, 2u);
    EXPECT_EQ(stats.command_sequence, 2u);
}

TEST_F(Scene3dAgentTest, TrackMappingInvalidatesOldChannelBatchesAndResetsOnlyIncompatibleBindings) {
    auto stage = root_motion_stage(false);
    root_turn(stage);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 10));
    uint64_t identity = scene3d_animation_action(state, "walk")->identity;
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"mask","channel":0,"value":0)", 1, 20)));
    auto* clip = stage.track->parent->as_element();
    ASSERT_TRUE(clip->remove_child(stage.track));
    ASSERT_TRUE(clip->append_child(stage.track));
    mutated();
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_EQ(scene3d_animation_action(state, "walk")->identity, identity);
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.pending_commands, 0u);
    EXPECT_EQ(stats.commands_rejected, 1u);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 10));
    Scene3dRootMotion motion = {};
    DomElement* source = nullptr;
    ASSERT_TRUE(scene3d_animation_root_motion(state, "hips", &source, &motion));
    EXPECT_NEAR(motion.translation.total[0], .4, 1e-12);
    auto* other = element("group", root);
    attr(other, "id", "other");
    attr(stage.track, "path", "other.position");
    ASSERT_EQ(scene3d_prepare_animations(root), state) << scene3d_diagnostic(root);
    EXPECT_NE(scene3d_animation_action(state, "walk")->identity, identity);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->time, 0);
    identity = scene3d_animation_action(state, "walk")->identity;
    attr(stage.track, "values", "0 0 0 nan 0 0");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    EXPECT_EQ(scene3d_animation_action(state, "walk")->identity, identity);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->time, 0);
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_FALSE(stats.faulted);
}

TEST_F(Scene3dAgentTest, CueReplayCopiesAHalfOpenAuthoredWindowWithoutChangingLiveRootsOrQueuedCommands) {
    auto stage = root_motion_stage(false);
    auto* clip = stage.track->parent->as_element();
    cue_marker(clip, "quarter", ".25");
    auto* later = cue_marker(clip, "later", ".75");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    auto* physics = scene3d_physics(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 10));
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"weight","value":0.5)", 1, 20)));
    uint64_t world = scene3d_physics_world_identity(physics);
    AnimationRootMotion before = {};
    ASSERT_TRUE(animation_mixer_root_motion(scene3d_animation_action(state, "walk")->mixer, 1, &before));
    RootFrame roots(1);
    Rooted<Item> result(
        roots, agent_command(R"({"operation":"animation_replay_events","from":0.25,"to":1.25,"deliver":false})"));
    ASSERT_FALSE(item_is_error(result.get()));
    auto events = ItemReader(item_attr(result.get(), "events").to_const()).asArray();
    ASSERT_EQ(events.length(), 3);
    EXPECT_STREQ(cue_field(events, 0, "marker").asString()->chars, "later");
    EXPECT_NEAR(cue_field(events, 0, "time").asFloat(), .75, 1e-12);
    EXPECT_STREQ(cue_field(events, 1, "type").asString()->chars, "loop");
    EXPECT_STREQ(cue_field(events, 2, "marker").asString()->chars, "quarter");
    EXPECT_NEAR(cue_field(events, 2, "time").asFloat(), 1.25, 1e-12);
    EXPECT_EQ(it2u(cue_field(events, 0, "action").item()), scene3d_animation_action(state, "walk")->identity);
    EXPECT_EQ(it2u(item_attr(result.get(), "replay_sequence")), 1u);
    EXPECT_TRUE(ItemReader(item_attr(result.get(), "authored").to_const()).asBool());
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.ticks, 10u);
    EXPECT_EQ(stats.pending_commands, 1u);
    EXPECT_EQ(stats.commands_applied, 0u);
    EXPECT_TRUE(stats.paused);
    EXPECT_EQ(scene3d_physics_world_identity(physics), world);
    EXPECT_NEAR(scene3d_animation_action(state, "walk")->time, .1, 1e-12);
    AnimationRootMotion after = {};
    ASSERT_TRUE(animation_mixer_root_motion(scene3d_animation_action(state, "walk")->mixer, 1, &after));
    EXPECT_EQ(after.epoch, before.epoch);
    EXPECT_EQ(after.sequence, before.sequence);
    EXPECT_DOUBLE_EQ(after.total[0], before.total[0]);
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .2, 1e-6);
    attr(later, "name", "edited");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    EXPECT_STREQ(cue_field(events, 0, "marker").asString()->chars, "later");
    EXPECT_EQ(it2u(item_attr(agent_command(R"({"operation":"animation_read"})"), "event_replays")), 1u);
}

TEST_F(Scene3dAgentTest, CueReplayRetainsPingPongDirectionsAndNativeOneShotControllerHandoffs) {
    auto stage = root_motion_stage(false);
    attr(stage.config, "timestep", ".25");
    auto* walk = stage.track->parent->as_element();
    attr(walk, "autoplay", "false");
    cue_marker(walk, "quarter", ".25");
    auto* controller = element("motion-controller", root);
    attr(controller, "id", "motion");
    attr(controller, "fade", "0");
    auto* first = element("motion-state", controller);
    attr(first, "name", "walking");
    attr(first, "clip", "walk");
    attr(first, "loop", "pingpong");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    RootFrame roots(1);
    Rooted<Item> result(roots,
                        agent_command(R"({"operation":"animation_replay_events","from":0,"to":2.25,"deliver":false})"));
    ASSERT_FALSE(item_is_error(result.get()));
    auto events = ItemReader(item_attr(result.get(), "events").to_const()).asArray();
    const double times[] = {.25, 1.75, 2.25}, directions[] = {1, -1, 1};
    unsigned markers = 0;
    for (int64_t i = 0; i < events.length(); i++) {
        auto field = [&](const char* name) { return cue_field(events, i, name); };
        if (!strcmp(field("type").asString()->chars, "marker")) {
            ASSERT_LT(markers, 3u);
            EXPECT_NEAR(field("time").asFloat(), times[markers], 1e-12);
            EXPECT_DOUBLE_EQ(field("direction").asFloat(), directions[markers++]);
        }
    }
    EXPECT_EQ(markers, 3u);
    attr(first, "loop", "repeat");
    attr(first, "time-scale", "-1");
    result.set(agent_command(R"({"operation":"animation_replay_events","from":0,"to":1,"deliver":false})"));
    ASSERT_FALSE(item_is_error(result.get()));
    events = ItemReader(item_attr(result.get(), "events").to_const()).asArray();
    markers = 0;
    for (int64_t i = 0; i < events.length(); i++) {
        if (!strcmp(cue_field(events, i, "type").asString()->chars, "marker")) {
            markers++;
            EXPECT_NEAR(cue_field(events, i, "time").asFloat(), .75, 1e-12);
            EXPECT_DOUBLE_EQ(cue_field(events, i, "direction").asFloat(), -1);
        }
    }
    EXPECT_EQ(markers, 1u);
    attr(first, "time-scale", "1");
    auto* idle = layer_track("idle", "hips.position", "0 0 0 0 0 0");
    attr(idle, "root-motion", "true");
    cue_marker(idle->parent->as_element(), "idle-quarter", ".25");
    attr(first, "loop", "once");
    attr(first, "next", "resting");
    auto* next = element("motion-state", controller);
    attr(next, "name", "resting");
    attr(next, "clip", "idle");
    result.set(agent_command(R"({"operation":"animation_replay_events","from":0.75,"to":1.5,"deliver":false})"));
    ASSERT_FALSE(item_is_error(result.get()));
    events = ItemReader(item_attr(result.get(), "events").to_const()).asArray();
    ASSERT_EQ(events.length(), 2);
    EXPECT_STREQ(cue_field(events, 0, "type").asString()->chars, "finished");
    EXPECT_STREQ(cue_field(events, 0, "clip").asString()->chars, "walk");
    EXPECT_NEAR(cue_field(events, 0, "time").asFloat(), 1, 1e-12);
    EXPECT_STREQ(cue_field(events, 1, "marker").asString()->chars, "idle-quarter");
    EXPECT_NEAR(cue_field(events, 1, "time").asFloat(), 1.25, 1e-12);
    auto* live = scene3d_animations(root);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(live, "walk")->time, 0);
    EXPECT_FALSE(scene3d_animation_action(live, "idle")->active);
}

TEST_F(Scene3dAgentTest, CueReplayKeepsAnimationOnlyFractionalClocksAndAuthoredContributionThresholds) {
    auto* object = element("group", root);
    attr(object, "id", "thing");
    auto* track = layer_track("pose", "thing.position", "0 0 0 1 0 0", false, ".25");
    attr(track->parent->as_element(), "autoplay", "true");
    cue_marker(track->parent->as_element(), "middle", ".5");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .205));
    Scene3dRuntimeStats before = {}, after = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &before));
    RootFrame roots(1);
    Rooted<Item> result(
        roots, agent_command(R"({"operation":"animation_replay_events","from":0.25,"to":0.75,"deliver":false})"));
    ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_EQ(it2u(item_attr(result.get(), "count")), 0u);
    attr(track, "weight", ".75");
    result.set(agent_command(R"({"operation":"animation_replay_events","from":0.25,"to":0.75,"deliver":false})"));
    ASSERT_FALSE(item_is_error(result.get()));
    auto events = ItemReader(item_attr(result.get(), "events").to_const()).asArray();
    ASSERT_EQ(events.length(), 1);
    EXPECT_DOUBLE_EQ(cue_field(events, 0, "weight").asFloat(), .75);
    EXPECT_NEAR(cue_field(events, 0, "time").asFloat(), .5, 1e-12);
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &after));
    EXPECT_EQ(after.ticks, before.ticks);
    EXPECT_EQ(after.presentations, before.presentations);
    EXPECT_DOUBLE_EQ(after.debt, before.debt);
    EXPECT_FALSE(after.paused);
    EXPECT_EQ(after.active_services, before.active_services);
    EXPECT_NEAR(animation_mixer_time(scene3d_animation_action(state, "pose")->mixer), .205, 1e-12);
}

TEST_F(Scene3dAgentTest, CueReplayRejectsInvalidWindowsAndKeepsEmptyWindowsAndQuietPrefixesBounded) {
    auto stage = root_motion_stage(false);
    auto* clip = stage.track->parent->as_element();
    cue_marker(clip, "quarter", ".25");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    Scene3dAnimationEvents capture;
    EXPECT_FALSE(scene3d_animation_collect(scene3d_animations(root), &capture));
    const char* invalid[] = {R"({"operation":"animation_replay_events","from":-0.01,"to":1,"deliver":false})",
                             R"({"operation":"animation_replay_events","from":0.015,"to":1,"deliver":false})",
                             R"({"operation":"animation_replay_events","from":2,"to":1,"deliver":false})",
                             R"({"operation":"animation_replay_events","from":0,"to":1000.01,"deliver":false})",
                             R"({"operation":"animation_replay_events","from":0,"to":1,"deliver":1})",
                             R"({"operation":"animation_replay_events","from":false,"to":1,"deliver":false})"};
    for (const char* request : invalid) {
        EXPECT_TRUE(item_is_error(agent_command(request))) << request;
    }
    RootFrame roots(1);
    Rooted<Item> result(roots,
                        agent_command(R"({"operation":"animation_replay_events","from":1,"to":1,"deliver":false})"));
    ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_EQ(it2u(item_attr(result.get(), "count")), 0u);
    EXPECT_EQ(it2u(item_attr(result.get(), "replay_sequence")), 1u);
    // a long silent prefix must not spend the separate 256-record window budget.
    attr(stage.config, "timestep", ".25");
    result.set(agent_command(R"({"operation":"animation_replay_events","from":300,"to":300.5,"deliver":false})"));
    ASSERT_FALSE(item_is_error(result.get()));
    auto events = ItemReader(item_attr(result.get(), "events").to_const()).asArray();
    ASSERT_EQ(events.length(), 1);
    EXPECT_NEAR(cue_field(events, 0, "time").asFloat(), 300.25, 1e-12);
    EXPECT_EQ(it2u(item_attr(result.get(), "replay_sequence")), 2u);
}

TEST_F(Scene3dAgentTest, CueReplayRejectsWindowOverflowAndFailedPrivatePhysicsWithoutPublishingLiveState) {
    auto stage = root_motion_stage(false);
    attr(stage.config, "timestep", ".25");
    cue_marker(stage.track->parent->as_element(), "quarter", ".25");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto* physics = scene3d_physics(root);
    uint64_t identity = scene3d_physics_world_identity(physics);
    EXPECT_TRUE(
        item_is_error(agent_command(R"({"operation":"animation_replay_events","from":0,"to":300,"deliver":true})")));
    auto* turn = root_turn(stage, "0 0 0 1 .7071067811865475 0 0 .7071067811865476");
    (void)turn;
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    EXPECT_TRUE(
        item_is_error(agent_command(R"({"operation":"animation_replay_events","from":0,"to":0.5,"deliver":true})")));
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root), &stats));
    EXPECT_EQ(stats.ticks, 0u);
    EXPECT_FALSE(stats.faulted);
    EXPECT_EQ(scene3d_physics_world_identity(physics), identity);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(scene3d_animations(root), "walk")->time, 0);
    EXPECT_EQ(it2u(item_attr(agent_command(R"({"operation":"animation_read"})"), "event_replays")), 0u);
}

TEST_F(Scene3dAgentTest, AnimationBatchesChangeRootWeightsAtTheSelectedTickWithoutRetainingCallerData) {
    auto stage = root_motion_stage(false);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    RootFrame roots(1);
    Rooted<Item> result(roots, animation_command("walk", R"("op":"weight","value":0.5)", 1, 2));
    ASSERT_FALSE(item_is_error(result.get()));
    auto* runtime = scene3d_runtime(root);
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.pending_commands, 1u);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->weight, 1);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 3));
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->weight, .5);
    EXPECT_NEAR(scene3d_animation_action(state, "walk")->time, .03, 1e-12);
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .04, 1e-6);
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.commands_applied, 1u);
    EXPECT_TRUE(stats.last_command_applied);
    EXPECT_EQ(stats.last_command_tick, 2u);
    EXPECT_EQ(stats.pending_commands, 0u);
    EXPECT_EQ(it2u(item_attr(result.get(), "pending_commands")), 1u);
}

TEST_F(Scene3dAgentTest, AnimationBatchesDoNotExtractSkippedPhasesAndRejectExcessiveRootWorkAtomically) {
    auto stage = root_motion_stage(false);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"phase","value":0.75)", 1, 1)));
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    EXPECT_NEAR(scene3d_animation_action(state, "walk")->time, .76, 1e-12);
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .02, 1e-6);
    auto identity = scene3d_animation_action(state, "walk")->identity;
    char commands[512];
    snprintf(commands, sizeof(commands),
             "[{\"clip\":\"walk\",\"identity\":\"%llu\",\"op\":\"weight\",\"value\":0.25},"
             "{\"clip\":\"walk\",\"identity\":\"%llu\",\"op\":\"rate\",\"value\":1000000}]",
             (unsigned long long)identity, (unsigned long long)identity);
    ASSERT_FALSE(item_is_error(animation_batch(commands, 2, 2)));
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->weight, 1);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->time_scale, 1);
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .04, 1e-6);
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_FALSE(stats.faulted);
    EXPECT_EQ(stats.commands_rejected, 1u);
    EXPECT_EQ(stats.commands_applied, 1u);
    EXPECT_NE(strstr(stats.command_diagnostic, "timing/root/cue"), nullptr);
}

TEST_F(Scene3dAgentTest, AnimationBatchesRejectStaleSourcesWorldsAndReplayGenerations) {
    auto stage = root_motion_stage(false);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    RootFrame roots(2);
    Rooted<Item> source(roots, agent_command(R"({"operation":"animation_read"})"));
    ASSERT_FALSE(item_is_error(source.get()));
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"weight","value":0.5)", 1, 10)));
    attr(stage.track, "values", "0 0 0 4 0 0");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    Scene3dRuntimeStats stats = {};
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.pending_commands, 0u);
    EXPECT_EQ(stats.commands_rejected, 1u);
    EXPECT_TRUE(item_is_error(animation_command("walk", R"("op":"weight","value":0.5)", 2, 10, source.get())));
    source.set(agent_command(R"({"operation":"animation_read"})"));
    ASSERT_FALSE(item_is_error(source.get()));
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"weight","value":0.5)", 2, 10)));
    ASSERT_TRUE(scene3d_seek(root, 2));
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.pending_commands, 0u);
    EXPECT_EQ(stats.commands_rejected, 2u);
    EXPECT_TRUE(item_is_error(animation_command("walk", R"("op":"weight","value":0.5)", 3, 10, source.get())));
    Rooted<Item> fresh(roots, agent_command(R"({"operation":"animation_read"})"));
    auto* physics = scene3d_physics(root);
    PhysicsCommand teleport = {};
    teleport.kind = PHYSICS_TELEPORT;
    teleport.body = scene3d_physics_character_body(physics, stage.body);
    teleport.pose.rotation.w = 1;
    teleport.pose.position.x = 5;
    PhysicsError error = {};
    ASSERT_TRUE(scene3d_physics_apply(physics, &teleport, 1, &error));
    EXPECT_TRUE(item_is_error(animation_command("walk", R"("op":"weight","value":0.5)", 3, 10, fresh.get())));
}

TEST_F(Scene3dAgentTest, AnimationBatchesPreservePausedRootClockOwnershipUntilExplicitTicks) {
    auto stage = root_motion_stage(false);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"weight","value":0.5)", 1, 1)));
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .5));
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.ticks, 0u);
    EXPECT_EQ(stats.pending_commands, 1u);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->time, 0);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(scene3d_physics(root), stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .01, 1e-6);
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.commands_applied, 1u);
}

TEST_F(Scene3dAgentTest, WideMorphCommandsStageAndPublishWithoutAliasingValues) {
    auto* config = element("physics", root);
    attr(config, "timestep", ".01"); attr(config, "state", "paused");
    auto* target = wide_morph_target();
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto identity = scene3d_animation_action(state, "wide")->identity;
    char commands[512];
    snprintf(commands, sizeof(commands),
        "[{\"clip\":\"wide\",\"identity\":\"%llu\",\"op\":\"play\",\"reset\":true},"
        "{\"clip\":\"wide\",\"identity\":\"%llu\",\"op\":\"phase\",\"value\":0.5}]",
        (unsigned long long)identity, (unsigned long long)identity);
    ASSERT_FALSE(item_is_error(animation_batch(commands, 1, 1)));
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    AnimationValue value = {};
    ASSERT_TRUE(scene3d_animation_value(state, target, "morph-weights", &value));
    ASSERT_EQ(value.count, 57u);
    for (unsigned i = 0; i < value.count; i++) EXPECT_NEAR(value.extended[i], i * .51, 1e-10);
    EXPECT_TRUE(item_is_error(animation_command("wide", R"("op":"phase","value":2)", 2, 2)));
    ASSERT_TRUE(scene3d_animation_value(state, target, "morph-weights", &value));
    for (unsigned i = 0; i < value.count; i++) EXPECT_NEAR(value.extended[i], i * .51, 1e-10);
    ASSERT_FALSE(item_is_error(animation_command("wide", R"("op":"weight","value":0.5)", 2, 2)));
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    ASSERT_TRUE(scene3d_animation_value(state, target, "morph-weights", &value));
    for (unsigned i = 0; i < value.count; i++) EXPECT_NEAR(value.extended[i], i * .26, 1e-10);
}

TEST_F(Scene3dAgentTest, AnimationBatchesPublishIndependentClipPlayAndPoseControls) {
    auto* config = element("physics", root);
    attr(config, "timestep", ".01");
    attr(config, "state", "paused");
    auto* object = element("group", root);
    attr(object, "id", "posed");
    layer_track("pose", "posed.position", "0 0 0 2 0 0");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto identity = scene3d_animation_action(state, "pose")->identity;
    char commands[1024];
    snprintf(commands, sizeof(commands),
             "[{\"clip\":\"pose\",\"identity\":\"%llu\",\"op\":\"play\",\"reset\":true},"
             "{\"clip\":\"pose\",\"identity\":\"%llu\",\"op\":\"phase\",\"value\":0.5},"
             "{\"clip\":\"pose\",\"identity\":\"%llu\",\"op\":\"weight\",\"value\":0.5},"
             "{\"clip\":\"pose\",\"identity\":\"%llu\",\"op\":\"mask\",\"channel\":0,\"value\":0.5}]",
             (unsigned long long)identity, (unsigned long long)identity, (unsigned long long)identity,
             (unsigned long long)identity);
    ASSERT_FALSE(item_is_error(animation_batch(commands, 1, 1)));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    AnimationValue pose = {};
    ASSERT_TRUE(scene3d_animation_value(state, object, "position", &pose));
    EXPECT_NEAR(pose.numbers[0], .255, 1e-12);
    EXPECT_NEAR(scene3d_animation_action(state, "pose")->time, .51, 1e-12);
    ASSERT_FALSE(item_is_error(animation_command("pose", R"("op":"stop")", 2, 2)));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    EXPECT_FALSE(scene3d_animation_value(state, object, "position", &pose));
    EXPECT_FALSE(scene3d_animation_action(state, "pose")->active);
}

TEST_F(Scene3dAgentTest, AnimationBatchesRejectCompatibilityControllerWritersAndBadTypedParameters) {
    auto stage = root_motion_stage(false);
    auto* controller = element("motion-controller", root);
    attr(controller, "id", "controller");
    attr(controller, "state", "walk");
    auto* choice = element("motion-state", controller);
    attr(choice, "name", "walk");
    attr(choice, "clip", "walk");
    attr(stage.track->parent->as_element(), "autoplay", "false");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    EXPECT_TRUE(item_is_error(animation_command("walk", R"("op":"weight","value":0.5)", 1, 1)));
    ASSERT_TRUE(root->remove_child(controller));
    mutated();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    EXPECT_TRUE(item_is_error(animation_command("walk", R"("op":"phase","value":2)", 1, 1)));
    EXPECT_TRUE(item_is_error(animation_command("walk", R"("op":"mask","channel":0,"value":-1)", 1, 1)));
    EXPECT_TRUE(item_is_error(animation_command("walk", R"("op":"pause","paused":"true")", 1, 1)));
    EXPECT_TRUE(item_is_error(animation_command("walk", R"("op":"fade","duration":-1)", 1, 1)));
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root), &stats));
    EXPECT_EQ(stats.command_sequence, 0u);
    EXPECT_EQ(stats.pending_commands, 0u);
}

TEST_F(Scene3dAgentTest, AnimationBatchesRespectSampledFractionsAndRestoreExactAnimationOnlyFrames) {
    auto* config = element("physics", root);
    attr(config, "timestep", ".01");
    auto* object = element("group", root);
    attr(object, "id", "posed");
    auto* track = layer_track("pose", "posed.position", "0 0 0 2 0 0");
    attr(track->parent->as_element(), "autoplay", "true");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .006));
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.next_command_tick, 2u);
    EXPECT_TRUE(item_is_error(animation_command("pose", R"("op":"phase","value":0.5)", 1, 1)));
    ASSERT_FALSE(item_is_error(animation_command("pose", R"("op":"phase","value":0.5)", 1, 2)));
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .019));
    EXPECT_NEAR(scene3d_animation_action(state, "pose")->time, .515, 1e-12);
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.ticks, 2u);
    EXPECT_EQ(stats.presentations, 2u);
    EXPECT_NEAR(stats.debt, .005, 1e-12);
    EXPECT_EQ(stats.pending_commands, 0u);
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .005));
    EXPECT_NEAR(scene3d_animation_action(state, "pose")->time, .52, 1e-12);
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.ticks, 3u);
    EXPECT_EQ(stats.presentations, 3u);
}

TEST_F(Scene3dAgentTest, AnimationBatchesWakeAnInactiveClockOnlyWhenPlaybackWasRequested) {
    auto* config = element("physics", root);
    attr(config, "timestep", ".01");
    auto* object = element("group", root);
    attr(object, "id", "posed");
    layer_track("pose", "posed.position", "0 0 0 2 0 0");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    ASSERT_FALSE(item_is_error(animation_command("pose", R"("op":"play","reset":true)", 1, 1)));
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .02));
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.ticks, 0u);
    EXPECT_EQ(stats.pending_commands, 1u);
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"play"})")));
    ASSERT_TRUE(scene3d_runtime_advance(runtime, .015));
    EXPECT_NEAR(scene3d_animation_action(state, "pose")->time, .015, 1e-12);
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.commands_applied, 1u);
    EXPECT_EQ(stats.pending_commands, 0u);
    EXPECT_EQ(stats.ticks, 1u);
}

TEST_F(Scene3dAgentTest, AnimationBatchesKeepSameTickFifoAndRejectAReplacedWorldAtDelivery) {
    auto stage = root_motion_stage(false);
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"weight","value":0.25)", 1, 1)));
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"weight","value":0.75)", 2, 1)));
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->weight, .75);
    Scene3dMatrix pose = {};
    auto* physics = scene3d_physics(root);
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .015, 1e-6);
    ASSERT_FALSE(item_is_error(animation_command("walk", R"("op":"weight","value":0.5)", 3, 2)));
    PhysicsCommand teleport = {};
    teleport.kind = PHYSICS_TELEPORT;
    teleport.body = scene3d_physics_character_body(physics, stage.body);
    teleport.pose.rotation.w = 1;
    teleport.pose.position.x = 5;
    PhysicsError error = {};
    ASSERT_TRUE(scene3d_physics_apply(physics, &teleport, 1, &error));
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->weight, .75);
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_NEAR(pose.v[12], 5.015, 1e-6);
    Scene3dRuntimeStats stats = {};
    ASSERT_TRUE(scene3d_runtime_stats(runtime, &stats));
    EXPECT_EQ(stats.commands_applied, 2u);
    EXPECT_EQ(stats.commands_rejected, 1u);
    EXPECT_EQ(stats.last_command_sequence, 3u);
    EXPECT_FALSE(stats.last_command_applied);
}

TEST_F(Scene3dAgentTest, RootRotationFeedbackCopiesCompletedOrientationsAndTypedMotionArrays) {
    auto stage = root_motion_stage(false);
    root_turn(stage);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 50));
    RootFrame roots(4);
    Rooted<Item> before(roots, agent_command(R"({"operation":"animation_read"})"));
    ASSERT_FALSE(item_is_error(before.get()));
    Rooted<Item> controller(roots,
                            ItemReader(item_attr(before.get(), "root_controllers").to_const()).asArray().get(0).item());
    auto component = [](Item value, const char* name, unsigned index) {
        return ItemReader(item_attr(value, name).to_const()).asArray().get(index).asFloat();
    };
    EXPECT_NEAR(component(controller.get(), "requested_rotation", 1), sin(acos(-1.0) / 400), 1e-10);
    EXPECT_NEAR(component(controller.get(), "achieved_rotation", 1), sin(acos(-1.0) / 400), 1e-10);
    EXPECT_NEAR(component(controller.get(), "quaternion", 1), sin(acos(-1.0) / 8), 1e-10);
    EXPECT_EQ(it2u(item_attr(controller.get(), "tick")), 50u);
    auto motions = ItemReader(item_attr(before.get(), "root_motion").to_const()).asArray();
    ASSERT_EQ(motions.length(), 2);
    Rooted<Item> orientation(roots, ItemNull);
    for (int64_t i = 0; i < motions.length(); i++) {
        auto motion = motions.get(i).item();
        const char* property = ItemReader(item_attr(motion, "property").to_const()).cstring();
        unsigned count = !strcmp(property, "quaternion") ? 4 : 3;
        EXPECT_EQ(ItemReader(item_attr(motion, "delta").to_const()).asArray().length(), count);
        EXPECT_EQ(ItemReader(item_attr(motion, "total").to_const()).asArray().length(), count);
        if (count == 4) {
            orientation.set(motion);
        }
    }
    ASSERT_FALSE(ItemReader(orientation.get().to_const()).isNull());
    EXPECT_NEAR(component(orientation.get(), "total", 1), sin(acos(-1.0) / 8), 1e-10);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    Rooted<Item> after(roots, agent_command(R"({"operation":"animation_read"})"));
    ASSERT_FALSE(item_is_error(after.get()));
    EXPECT_NEAR(component(controller.get(), "quaternion", 1), sin(acos(-1.0) / 8), 1e-10);
    EXPECT_EQ(it2u(item_attr(controller.get(), "tick")), 50u);
}

TEST_F(Scene3dAgentTest, RootMotionFeedbackCopiesBlockedAndSlidingMovementWithoutAdvancingReads) {
    auto stage = root_motion_stage();
    attr(stage.track, "values", "0 0 0 2 0 2");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    auto* runtime = scene3d_runtime(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 80));
    RootFrame roots(4);
    Rooted<Item> first(roots, agent_command(R"({"operation":"animation_read"})"));
    ASSERT_FALSE(item_is_error(first.get()));
    Rooted<Item> controller(roots,
                            ItemReader(item_attr(first.get(), "root_controllers").to_const()).asArray().get(0).item());
    auto component = [](Item value, const char* key, unsigned index) {
        return ItemReader(item_attr(value, key).to_const()).asArray().get(index).asFloat();
    };
    EXPECT_EQ(it2u(item_attr(controller.get(), "tick")), 80u);
    EXPECT_TRUE(ItemReader(item_attr(controller.get(), "blocked").to_const()).asBool());
    EXPECT_TRUE(ItemReader(item_attr(controller.get(), "wall").to_const()).asBool());
    EXPECT_NEAR(component(controller.get(), "requested", 0), .02, 1e-12);
    EXPECT_NEAR(component(controller.get(), "achieved", 0), 0, 1e-7);
    EXPECT_NEAR(component(controller.get(), "achieved", 2), .02, 1e-7);
    EXPECT_NEAR(component(controller.get(), "position", 2), 1.6, 1e-5);
    Rooted<Item> repeated(roots, agent_command(R"({"operation":"animation_read"})"));
    Rooted<Item> again(roots,
                       ItemReader(item_attr(repeated.get(), "root_controllers").to_const()).asArray().get(0).item());
    EXPECT_EQ(it2u(item_attr(again.get(), "sequence")), it2u(item_attr(controller.get(), "sequence")));
    EXPECT_EQ(it2u(item_attr(again.get(), "tick")), 80u);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    EXPECT_NEAR(component(controller.get(), "position", 2), 1.6, 1e-5);
}

TEST_F(Scene3dAgentTest, RootMotionRejectsBadSourcesProfilesAndSecondWritersWithoutLosingFeedback) {
    auto stage = root_motion_stage(false);
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    auto* runtime = scene3d_runtime(root);
    auto* physics = scene3d_physics(root);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 10));
    auto identity = scene3d_physics_world_identity(physics);
    RootFrame roots(3);
    Rooted<Item> before(roots, scene3d_physics_root_snapshot(physics));
    Rooted<Item> saved(roots, ItemReader(before.get().to_const()).asArray().get(0).item());
    Rooted<Item> current(roots, ItemNull);
    struct Invalid {
        const char* key;
        const char* value;
        const char* restore;
    };
    for (const auto& invalid :
         {Invalid{"root-motion-source", "missing", "hips"}, Invalid{"root-motion-skin", "-1", ".001"},
          Invalid{"root-motion-max-slides", "1.5", "8"}, Invalid{"type", "dynamic", "kinematic-position"}}) {
        attr(stage.body, invalid.key, invalid.value);
        EXPECT_FALSE(scene3d_runtime_step(runtime, 1));
        EXPECT_EQ(scene3d_physics(root), physics);
        EXPECT_EQ(scene3d_physics_world_identity(physics), identity);
        current.set(scene3d_physics_root_snapshot(physics));
        auto record = ItemReader(current.get().to_const()).asArray().get(0).item();
        EXPECT_STREQ(ItemReader(item_attr(record, "source").to_const()).cstring(), "hips");
        EXPECT_EQ(it2u(item_attr(record, "tick")), 10u);
        attr(stage.body, invalid.key, invalid.restore);
        ASSERT_NE(scene3d_prepare_animations(root), nullptr) << scene3d_diagnostic(root);
    }
    PhysicsError error = {};
    PhysicsCommand target = {};
    target.kind = PHYSICS_TARGET;
    target.body = scene3d_physics_character_body(physics, stage.body);
    target.pose.rotation.w = 1;
    target.pose.position.x = 10;
    EXPECT_FALSE(scene3d_physics_apply(physics, &target, 1, &error));
    EXPECT_NE(strstr(error.message, "owns"), nullptr);
    ASSERT_TRUE(scene3d_runtime_step(runtime, 1));
    Scene3dMatrix pose = {};
    ASSERT_TRUE(scene3d_physics_pose(physics, stage.body, &pose));
    EXPECT_NEAR(pose.v[12], .22, 1e-5);
    EXPECT_EQ(it2u(item_attr(saved.get(), "tick")), 10u);
}

TEST_F(Scene3dAgentTest, RootMotionRejectsNavigationAsASecondNativeBodyWriter) {
    auto stage = root_motion_stage(false);
    navigation_asset("walkable");
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    EXPECT_TRUE(item_is_error(attach_agent("a0", "walker")));
    auto* physics = scene3d_physics(root);
    EXPECT_TRUE(scene3d_physics_root_owns_body(physics, stage.body));
    EXPECT_FALSE(scene3d_navigation_body_owned(scene3d_navigation(root), stage.body));
}

TEST_F(Scene3dAgentTest, RootMotionSourceAdmissionKeepsAnExistingNavigationOwner) {
    DomElement* walker = nullptr;
    agent_stage(1, nullptr, nullptr, &walker);
    ASSERT_FALSE(item_is_error(attach_agent()));
    auto* physics = scene3d_physics(root);
    auto identity = scene3d_physics_world_identity(physics);
    attr(walker, "root-motion-source", "hips");
    EXPECT_EQ(scene3d_prepare_animations(root), nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root), "navigation controller"), nullptr);
    EXPECT_EQ(scene3d_physics_world_identity(physics), identity);
    EXPECT_TRUE(scene3d_navigation_body_owned(scene3d_navigation(root), walker));
    EXPECT_FALSE(scene3d_physics_root_owns_body(physics, walker));
    ASSERT_TRUE(walker->remove_attribute("root-motion-source"));
    mutated();
    ASSERT_NE(scene3d_prepare_animations(root), nullptr);
    ASSERT_FALSE(
        item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
    EXPECT_TRUE(scene3d_navigation_body_owned(scene3d_navigation(root), walker));
}

TEST_F(Scene3dAgentTest, RootTranslationSnapshotsRetainTotalsAndControllerPoseSeekIsMotionless) {
    auto* object = element("group", root);
    attr(object, "id", "root-bone");
    auto* track = layer_track("walk", "root-bone.position", "0 0 0 2 0 0");
    attr(track, "root-motion", "true");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    ASSERT_TRUE(animation_action_play(scene3d_animation_action(state, "walk")));
    ASSERT_TRUE(scene3d_animation_update(state, .5));
    RootFrame roots(6);
    Rooted<Item> first(roots, agent_command(R"({"operation":"animation_read"})"));
    ASSERT_FALSE(item_is_error(first.get()));
    Rooted<Item> saved(roots, ItemReader(item_attr(first.get(), "root_motion").to_const()).asArray().get(0).item());
    auto component = [](Item motion, const char* name) {
        return ItemReader(item_attr(motion, name).to_const()).asArray().get(0).asFloat();
    };
    EXPECT_DOUBLE_EQ(component(saved.get(), "delta"), 1);
    EXPECT_DOUBLE_EQ(component(saved.get(), "total"), 1);
    auto epoch = it2u(item_attr(saved.get(), "epoch"));
    auto sequence = it2u(item_attr(saved.get(), "sequence"));
    Rooted<Item> unchanged(roots, agent_command(R"({"operation":"animation_read"})"));
    Rooted<Item> current(roots,
                         ItemReader(item_attr(unchanged.get(), "root_motion").to_const()).asArray().get(0).item());
    EXPECT_EQ(it2u(item_attr(current.get(), "sequence")), sequence);
    attr(track, "root-motion", "invalid");
    EXPECT_TRUE(item_is_error(agent_command(R"({"operation":"animation_read"})")));
    EXPECT_EQ(scene3d_animations(root), state);
    EXPECT_DOUBLE_EQ(scene3d_animation_action(state, "walk")->time, .5);
    attr(track, "root-motion", "true");
    attr(track, "values", "0 0 0 4 0 0");
    current.set(agent_command(R"({"operation":"animation_read"})"));
    ASSERT_FALSE(item_is_error(current.get()));
    Rooted<Item> changed(roots, ItemReader(item_attr(current.get(), "root_motion").to_const()).asArray().get(0).item());
    EXPECT_DOUBLE_EQ(component(changed.get(), "total"), 1);
    EXPECT_DOUBLE_EQ(component(changed.get(), "delta"), 0);
    EXPECT_EQ(it2u(item_attr(changed.get(), "epoch")), epoch);
    EXPECT_DOUBLE_EQ(component(saved.get(), "delta"), 1);
    first.set(ItemNull);
    auto* controller = element("motion-controller", root);
    attr(controller, "id", "controller");
    attr(controller, "state", "walk");
    auto* control = element("motion-state", controller);
    attr(control, "name", "walk");
    attr(control, "clip", "walk");
    ASSERT_EQ(scene3d_prepare_animations(root), state);
    ASSERT_TRUE(scene3d_animation_seek(state, .75));
    Rooted<Item> sought(roots, agent_command(R"({"operation":"animation_read"})"));
    current.set(ItemReader(item_attr(sought.get(), "root_motion").to_const()).asArray().get(0).item());
    EXPECT_DOUBLE_EQ(component(current.get(), "delta"), 0);
    EXPECT_DOUBLE_EQ(component(current.get(), "total"), 0);
    EXPECT_GT(it2u(item_attr(current.get(), "epoch")), epoch);
    EXPECT_DOUBLE_EQ(component(saved.get(), "total"), 1);
    AnimationValue pose = {};
    ASSERT_TRUE(scene3d_animation_value(state, object, "position", &pose));
    EXPECT_DOUBLE_EQ(pose.numbers[0], 0);
}

TEST_F(Scene3dAgentTest, AnimationTimingSnapshotsAreCopiedRootedAndDoNotAdvancePlayback) {
    auto* plane = mesh();
    attr(plane, "id", "observed");
    auto* track = layer_track("observed-motion", "observed.position", "0 0 0 2 0 0");
    auto* state = scene3d_prepare_animations(root);
    ASSERT_NE(state, nullptr);
    ASSERT_TRUE(animation_action_play(scene3d_animation_action(state, "observed-motion")));
    ASSERT_TRUE(scene3d_animation_seek(state, .5));
    RootFrame roots(5);
    Rooted<Item> first(roots, agent_command(R"({"operation":"animation_read"})"));
    ASSERT_FALSE(item_is_error(first.get()));
    Rooted<Item> clips(roots, item_attr(first.get(), "clips"));
    ASSERT_EQ(ItemReader(clips.get().to_const()).asArray().length(), 1);
    Rooted<Item> copied(roots, ItemReader(clips.get().to_const()).asArray().get(0).item());
    EXPECT_DOUBLE_EQ(ItemReader(item_attr(copied.get(), "time").to_const()).asFloat(), .5);
    uint64_t revision = it2u(item_attr(first.get(), "revision"));
    attr(track, "values", "0 0 0 4 0 0");
    Rooted<Item> second(roots, agent_command(R"({"operation":"animation_read"})"));
    ASSERT_FALSE(item_is_error(second.get()));
    EXPECT_EQ(it2u(item_attr(second.get(), "revision")), revision + 1);
    EXPECT_DOUBLE_EQ(ItemReader(item_attr(second.get(), "time").to_const()).asFloat(), .5);
    ASSERT_TRUE(scene3d_animation_update(state, .1));
    Rooted<Item> current(roots, agent_command(R"({"operation":"animation_read"})"));
    ASSERT_FALSE(item_is_error(current.get()));
    EXPECT_NEAR(ItemReader(item_attr(current.get(), "time").to_const()).asFloat(), .6, 1e-12);
    EXPECT_DOUBLE_EQ(ItemReader(item_attr(first.get(), "time").to_const()).asFloat(), .5);
    EXPECT_DOUBLE_EQ(ItemReader(item_attr(copied.get(), "time").to_const()).asFloat(), .5);
    EXPECT_STREQ(ItemReader(item_attr(copied.get(), "clip").to_const()).cstring(), "observed-motion");
    EXPECT_EQ(it2u(item_attr(first.get(), "revision")), revision);
    Scene3dRuntimeStats clock = {};
    ASSERT_TRUE(scene3d_runtime_stats(scene3d_runtime(root), &clock));
    EXPECT_EQ(clock.ticks, 0u);
}

TEST_F(Scene3dAgentTest, NavigationAgentsFollowAchievedCapsuleMotionAndReportArrival) {
    agent_stage();ASSERT_FALSE(item_is_error(attach_agent()));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,6.5]})")));
    auto* runtime=scene3d_runtime(root);ASSERT_NE(runtime,nullptr);ASSERT_TRUE(scene3d_runtime_step(runtime,60));
    Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");ASSERT_FALSE(item_is_error(result));auto read=ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"arrived")<<read.get("diagnostic").cstring();EXPECT_EQ(read.get("queries").asInt(),1);EXPECT_FALSE(read.get("pending").asBool());
    auto point=read.get("position").asArray();EXPECT_NEAR(point.get(0).asFloat(),6.5,.05);EXPECT_NEAR(point.get(1).asFloat(),0,1e-5);EXPECT_NEAR(point.get(2).asFloat(),6.5,.05);
    EXPECT_TRUE(read.get("complete").asBool());Scene3dRuntimeStats clock={};ASSERT_TRUE(scene3d_runtime_stats(runtime,&clock));EXPECT_EQ(clock.ticks,60u);
}
TEST_F(Scene3dAgentTest, NavigationAgentsRespectPausedPhysicsAndJoinExplicitPhysicsBatches) {
    DomElement* config=nullptr;agent_stage(1,&config);ASSERT_FALSE(item_is_error(attach_agent()));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,1.5]})")));
    auto* runtime=scene3d_runtime(root);ASSERT_TRUE(scene3d_runtime_advance(runtime,1));Scene3dRuntimeStats clock={};ASSERT_TRUE(scene3d_runtime_stats(runtime,&clock));EXPECT_EQ(clock.ticks,0u);EXPECT_EQ(clock.active_services,0u);
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})")));
    MarkBuilder builder(doc.input);Item step=builder.map().put("operation","step").put("ticks",2).final();
    ASSERT_FALSE(item_is_error(scene3d_physics_control(root,step)));Item read=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    EXPECT_GT(ItemReader(read.to_const()).asMap().get("position").asArray().get(0).asFloat(),1.5);
    ASSERT_TRUE(scene3d_runtime_stats(runtime,&clock));EXPECT_EQ(clock.ticks,2u);
    attr(config,"state","playing");ASSERT_TRUE(scene3d_runtime_pause(runtime,false));ASSERT_TRUE(scene3d_runtime_advance(runtime,.1));
    ASSERT_TRUE(scene3d_runtime_stats(runtime,&clock));EXPECT_EQ(clock.ticks,3u);EXPECT_EQ(clock.active_services,2u);
}
TEST_F(Scene3dAgentTest, NavigationAgentsFollowPhysicalRampHeightsInBothDirections) {
    agent_terrain("0 0 0 0 0 8 8 2 8 8 2 0","0 1 2 0 2 3",
        R"({"type":"bake","settings":{"low":[0,-1,0],"high":[8,5,8],"cell_size":0.5,"cell_height":0.125,"radius":0.25,"height":1.25,"max_step":0.25,"max_slope":0.5,"representation":"polygons"},"triangles":[[[0,0,0],[0,0,8],[8,2,8]],[[0,0,0],[8,2,8],[8,2,0]]]})","1.5 .891463 1.5");
    ASSERT_FALSE(item_is_error(attach_agent()));
    auto* runtime=scene3d_runtime(root);
    const char* targets[]={R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,1.625,1.5]})",
        R"({"operation":"navigation_agent_target","agent":"a0","target":[1.5,0.375,1.5]})"};
    for(unsigned leg=0;leg<2;leg++) {
        ASSERT_FALSE(item_is_error(agent_command(targets[leg])));ASSERT_TRUE(scene3d_runtime_step(runtime,100));
        Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
        ASSERT_STREQ(read.get("status").cstring(),"arrived")<<read.get("diagnostic").cstring();
        auto position=read.get("position").asArray();double x=position.get(0).asFloat(),y=position.get(1).asFloat();
        EXPECT_NEAR(x,leg?1.5:6.5,0.05);
        // the capsule's normal clearance raises its bottom above a slope; voxel floor heights are not physical support.
        EXPECT_NEAR(y,0.25*x+.21*(sqrt(1+.25*.25)-1),2e-5);
    }
}
TEST_F(Scene3dAgentTest, NavigationAgentsClimbAndDescendAnAdmittedStep) {
    agent_terrain("0 0 0 0 0 8 3 0 8 3 0 0 3 .25 0 3 .25 8 5 .25 8 5 .25 0 5 0 0 5 0 8 8 0 8 8 0 0",
        "0 1 2 0 2 3 3 2 5 3 5 4 4 5 6 4 6 7 8 7 6 8 6 9 8 9 10 8 10 11",
        R"({"type":"bake","settings":{"low":[0,-1,0],"high":[8,4,8],"cell_size":0.5,"cell_height":0.125,"radius":0.25,"height":1.25,"max_step":0.25,"representation":"polygons"},"triangles":[[[0,0,0],[0,0,8],[3,0,8]],[[0,0,0],[3,0,8],[3,0,0]],[[3,0.25,0],[3,0.25,8],[5,0.25,8]],[[3,0.25,0],[5,0.25,8],[5,0.25,0]],[[5,0,0],[5,0,8],[8,0,8]],[[5,0,0],[8,0,8],[8,0,0]]]})","1.5 .51 1.5");
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_attach","agent":"a0","asset":"walkable","movement":{"body":"walker0","skin":0.01,"snap_distance":0.3}})")));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,1.5]})")));
    double highest=0;auto* runtime=scene3d_runtime(root);
    for(unsigned tick=0;tick<100;tick++) {
        ASSERT_TRUE(scene3d_runtime_step(runtime,1));Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
        highest=fmax(highest,read.get("position").asArray().get(1).asFloat());
        ASSERT_TRUE(!strcmp(read.get("status").cstring(),"moving")||!strcmp(read.get("status").cstring(),"arrived"))<<read.get("status").cstring()<<": "<<read.get("diagnostic").cstring();
    }
    Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"arrived");EXPECT_GT(highest,0.24);EXPECT_NEAR(read.get("position").asArray().get(1).asFloat(),0,1e-5);
}
static double agent_horizontal_separation(const NavigationVec* before, const NavigationVec* after) {
    // independent closest-time oracle checks the complete pair of movement chords.
    double x = before[1].x - before[0].x, z = before[1].z - before[0].z;
    double dx = (after[1].x - before[1].x) - (after[0].x - before[0].x);
    double dz = (after[1].z - before[1].z) - (after[0].z - before[0].z);
    double squared = dx * dx + dz * dz;
    double t = squared ? fmax(0, fmin(1, -(x * dx + z * dz) / squared)) : 0;
    return hypot(x + t * dx, z + t * dz);
}
TEST_F(Scene3dAgentTest, NavigationAgentsAvoidHeadOnMovementWithSimultaneousTargets) {
    agent_stage(2);
    attr(dom_find_element_by_id(root, "walker0"), "position", "1.5 .51 4");
    attr(dom_find_element_by_id(root, "walker1"), "position", "6.5 .51 4");
    ASSERT_FALSE(item_is_error(attach_agent("a0", "walker0", R"({"stuck_time":8,"path_distance":2})")));
    ASSERT_FALSE(item_is_error(attach_agent("a1", "walker1", R"({"stuck_time":8,"path_distance":2})")));
    ASSERT_FALSE(
        item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,4]})")));
    ASSERT_FALSE(
        item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a1","target":[1.5,0,4]})")));
    NavigationVec previous[] = {{1.5, 0, 4}, {6.5, 0, 4}}, points[2];
    double lateral = 0;
    RootFrame roots(2);
    Rooted<Item> first(roots, ItemNull), second(roots, ItemNull);
    for (unsigned tick = 0; tick < 140; tick++) {
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        first.set(agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})"));
        second.set(agent_command(R"({"operation":"navigation_agent_read","agent":"a1"})"));
        agent_pair_positions(points);
        EXPECT_GE(agent_horizontal_separation(previous, points), .42 - 1e-7) << tick;
        for (unsigned i = 0; i < 2; i++) {
            lateral = fmax(lateral, fabs(points[i].z - 4));
            previous[i] = points[i];
        }
    }
    EXPECT_STREQ(ItemReader(first.get().to_const()).asMap().get("status").cstring(), "arrived");
    EXPECT_STREQ(ItemReader(second.get().to_const()).asMap().get("status").cstring(), "arrived");
    EXPECT_GT(lateral, .15);
}
TEST_F(Scene3dAgentTest, NavigationAgentsAvoidCrossingRoutesWithReversedAttachmentOrder) {
    agent_stage(2);
    attr(dom_find_element_by_id(root, "walker0"), "position", "1.5 .51 4");
    attr(dom_find_element_by_id(root, "walker1"), "position", "4 .51 1.5");
    ASSERT_FALSE(item_is_error(attach_agent("a1", "walker1", R"({"stuck_time":8,"path_distance":2})")));
    ASSERT_FALSE(item_is_error(attach_agent("a0", "walker0", R"({"stuck_time":8,"path_distance":2})")));
    ASSERT_FALSE(
        item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,4]})")));
    ASSERT_FALSE(
        item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a1","target":[4,0,6.5]})")));
    NavigationVec previous[] = {{1.5, 0, 4}, {4, 0, 1.5}}, points[2];
    for (unsigned tick = 0; tick < 140; tick++) {
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        agent_pair_positions(points);
        EXPECT_GE(agent_horizontal_separation(previous, points), .42 - 1e-7) << tick;
        for (unsigned i = 0; i < 2; i++)
            previous[i] = points[i];
    }
    Item result = agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    EXPECT_STREQ(ItemReader(result.to_const()).asMap().get("status").cstring(), "arrived");
    result = agent_command(R"({"operation":"navigation_agent_read","agent":"a1"})");
    EXPECT_STREQ(ItemReader(result.to_const()).asMap().get("status").cstring(), "arrived");
}
TEST_F(Scene3dAgentTest, NavigationAgentsAvoidIdleCapsulesWithoutMovingThem) {
    agent_stage(2);
    attr(dom_find_element_by_id(root, "walker0"), "position", "1.5 .51 4");
    attr(dom_find_element_by_id(root, "walker1"), "position", "4 .51 4");
    ASSERT_FALSE(item_is_error(attach_agent("a0", "walker0", R"({"stuck_time":8,"path_distance":2})")));
    ASSERT_FALSE(item_is_error(attach_agent("a1", "walker1")));
    ASSERT_FALSE(
        item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,4]})")));
    NavigationVec previous[] = {{1.5, 0, 4}, {4, 0, 4}}, points[2];
    double lateral = 0;
    for (unsigned tick = 0; tick < 140; tick++) {
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        agent_pair_positions(points);
        EXPECT_GE(agent_horizontal_separation(previous, points), .42 - 1e-7) << tick;
        EXPECT_DOUBLE_EQ(points[1].x, 4);
        EXPECT_DOUBLE_EQ(points[1].z, 4);
        lateral = fmax(lateral, fabs(points[0].z - 4));
        for (unsigned i = 0; i < 2; i++)
            previous[i] = points[i];
    }
    Item result = agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    EXPECT_STREQ(ItemReader(result.to_const()).asMap().get("status").cstring(), "arrived");
    EXPECT_GT(lateral, .3);
}
TEST_F(Scene3dAgentTest, NavigationAgentsHonorExplicitPriorityAndPublishOnePhysicsBatch) {
    agent_stage(2);
    RootFrame roots(1);
    Rooted<Item> capabilities(roots, agent_command(R"({"operation":"capabilities"})"));
    EXPECT_TRUE(ItemReader(item_attr(capabilities.get(), "navigation_avoidance_baked").to_const()).asBool());
    EXPECT_TRUE(ItemReader(item_attr(capabilities.get(), "navigation_dirty_tiles").to_const()).asBool());
    EXPECT_TRUE(ItemReader(item_attr(capabilities.get(), "animation_masks").to_const()).asBool());
    EXPECT_TRUE(ItemReader(item_attr(capabilities.get(), "animation_reference_additive").to_const()).asBool());
    EXPECT_TRUE(ItemReader(item_attr(capabilities.get(), "animation_reconciliation").to_const()).asBool());
    EXPECT_TRUE(ItemReader(item_attr(capabilities.get(), "animation_snapshots").to_const()).asBool());
    EXPECT_FALSE(ItemReader(item_attr(capabilities.get(), "animation_graphs").to_const()).asBool());
    EXPECT_FALSE(ItemReader(item_attr(capabilities.get(), "navigation").to_const()).asBool());
    attr(dom_find_element_by_id(root, "walker0"), "position", "1.5 .51 4");
    attr(dom_find_element_by_id(root, "walker1"), "position", "6.5 .51 4");
    ASSERT_FALSE(item_is_error(
        attach_agent("a0", "walker0", R"({"stuck_time":8,"path_distance":2,"avoidance":{"priority":1}})")));
    ASSERT_FALSE(item_is_error(
        attach_agent("a1", "walker1", R"({"stuck_time":8,"path_distance":2,"avoidance":{"priority":0}})")));
    ASSERT_FALSE(
        item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,4]})")));
    ASSERT_FALSE(
        item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a1","target":[1.5,0,4]})")));
    NavigationVec previous[] = {{1.5, 0, 4}, {6.5, 0, 4}}, points[2];
    double lateral[2] = {};
    auto* physics = scene3d_physics(root);
    uint64_t generation = scene3d_physics_generation(physics);
    for (unsigned tick = 0; tick < 140; tick++) {
        ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 1));
        // one target publication plus one completed physics tick, regardless of the number of agents.
        if (!tick)
            EXPECT_EQ(scene3d_physics_generation(physics), generation + 2);
        agent_pair_positions(points);
        EXPECT_GE(agent_horizontal_separation(previous, points), .42 - 1e-7) << tick;
        for (unsigned i = 0; i < 2; i++) {
            lateral[i] = fmax(lateral[i], fabs(points[i].z - 4));
            previous[i] = points[i];
        }
        Item result = agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
        auto read = ItemReader(result.to_const()).asMap();
        if (!strcmp(read.get("status").cstring(), "moving")) {
            auto preferred = read.get("preferred_velocity").asArray();
            auto chosen = read.get("avoidance_velocity").asArray();
            EXPECT_NEAR(chosen.get(0).asFloat(), preferred.get(0).asFloat(), 1e-12);
            EXPECT_NEAR(chosen.get(2).asFloat(), preferred.get(2).asFloat(), 1e-12);
        }
    }
    EXPECT_LT(lateral[0], lateral[1]);
    EXPECT_GT(lateral[1], .3);
    for (const char* request : {R"({"operation":"navigation_agent_read","agent":"a0"})",
                                R"({"operation":"navigation_agent_read","agent":"a1"})"}) {
        Item result = agent_command(request);
        EXPECT_STREQ(ItemReader(result.to_const()).asMap().get("status").cstring(), "arrived");
    }
}
TEST_F(Scene3dAgentTest, NavigationAvoidanceExhaustionStopsAndRequiresAnExplicitNewTarget) {
    agent_stage(2);
    ASSERT_FALSE(item_is_error(attach_agent("a0", "walker0", R"({"avoidance":{"max_solver_tests":0}})")));
    ASSERT_FALSE(item_is_error(attach_agent("a1", "walker1")));
    ASSERT_FALSE(
        item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    Item result = agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    auto read = ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(), "budget_exhausted");
    EXPECT_STREQ(read.get("avoidance").asMap().get("status").cstring(), "budget_exhausted");
    EXPECT_EQ(read.get("avoidance").asMap().get("neighbors").asInt(), 1);
    EXPECT_EQ(read.get("avoidance").asMap().get("solver_tests").asInt(), 0);
    EXPECT_DOUBLE_EQ(read.get("position").asArray().get(0).asFloat(), 1.5);
    int64_t generation = read.get("generation").asInt();
    EXPECT_TRUE(item_is_error(
        agent_command(R"({"operation":"navigation_agent_avoidance","agent":"a0","options":{"priority":-0.1}})")));
    EXPECT_TRUE(item_is_error(
        agent_command(R"({"operation":"navigation_agent_avoidance","agent":"a0","options":{"time_horizon":0}})")));
    EXPECT_TRUE(item_is_error(
        agent_command(R"({"operation":"navigation_agent_avoidance","agent":"a0","options":{"max_neighbors":32}})")));
    result = agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    EXPECT_EQ(ItemReader(result.to_const()).asMap().get("generation").asInt(), generation);
    ASSERT_FALSE(item_is_error(agent_command(
        R"({"operation":"navigation_agent_avoidance","agent":"a0","options":{"max_solver_tests":1024}})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 2));
    result = agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    EXPECT_STREQ(ItemReader(result.to_const()).asMap().get("status").cstring(), "budget_exhausted");
    EXPECT_DOUBLE_EQ(ItemReader(result.to_const()).asMap().get("position").asArray().get(0).asFloat(), 1.5);
    ASSERT_FALSE(
        item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[2,0,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root), 20));
    result = agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    EXPECT_STREQ(ItemReader(result.to_const()).asMap().get("status").cstring(), "arrived");
}
TEST_F(Scene3dAgentTest, NavigationAgentsDoNotClaimArrivalWithoutPhysicalSupport) {
    DomElement* ground=nullptr;agent_stage(1,nullptr,&ground);attr(ground,"position","4 -5.5 4");
    ASSERT_FALSE(item_is_error(attach_agent()));ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[1.5,0,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),3));Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"blocked");EXPECT_STREQ(read.get("diagnostic").cstring(),"navigation agent: controller target has no ground support within snap distance");
    EXPECT_NEAR(read.get("position").asArray().get(1).asFloat(),0,1e-12);
}
TEST_F(Scene3dAgentTest, NavigationAgentsRejectAnUnbakedLowerFloorDespitePermissiveSlopeSettings) {
    DomElement *ground=nullptr,*walker=nullptr;agent_stage(1,nullptr,&ground,&walker);
    attr(ground,"position","4 -1 4");attr(walker,"position","1.5 .01 1.5");
    ASSERT_FALSE(item_is_error(attach_agent()));ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),3));Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"off_surface");EXPECT_NEAR(read.get("position").asArray().get(1).asFloat(),-.5,1e-12);
}
TEST_F(Scene3dAgentTest, NavigationTerrainSupportSpansSurviveExportAndStoredAssetReload) {
    NavigationBakeSettings settings={{0,-1,0},{4,4,4},.5,.125,.1,1.25,.25,.5,NAVIGATION_MAX_NODES,NAVIGATION_BAKE_MAX_FRAGMENTS,NAVIGATION_BAKE_MAX_WORK,NAVIGATION_BAKE_POLYGONS};
    NavigationBakeTriangle triangles[]={{{{0,0,0},{0,0,4},{4,1,4}},UINT32_MAX,1,true},{{{0,0,0},{4,1,4},{4,1,0}},UINT32_MAX,1,true}};
    NavigationBakeDesc description={triangles,2,settings,nullptr,nullptr};NavigationCompiled original,restored;NavigationError error={};
    ASSERT_TRUE(navigation_bake_create(&description,&original.bake,&error));char hash[65];ASSERT_TRUE(navigation_bake_settings_hash(&settings,hash));
    RootFrame roots(1);Rooted<Item> exported(roots,navigation_bake_value(original.bake,"0000000000000000000000000000000000000000000000000000000000000000",hash));
    ASSERT_FALSE(item_is_error(exported.get()));ASSERT_TRUE(navigation_compile(&restored,ItemReader(exported.get().to_const())))<<restored.diagnostic;
    EXPECT_TRUE(navigation_bake_equal(original.bake,restored.bake));NavigationBakeStats stats={};ASSERT_TRUE(navigation_bake_stats(restored.bake,&stats));
    bool found=false;for(uint64_t id=1;id<=stats.cells;id++){NavigationBakeCell cell={};ASSERT_TRUE(navigation_bake_cell(restored.bake,id,&cell));found|=cell.support_span>0;}
    EXPECT_TRUE(found);
}
TEST_F(Scene3dAgentTest, NavigationAgentsRetainStackedFloorIdentityWithCoarseVerticalSpans) {
    agent_terrain("0 0 0 0 0 8 8 0 8 8 0 0 0 1.75 0 0 1.75 8 8 1.75 8 8 1.75 0","0 1 2 0 2 3 4 5 6 4 6 7",
        R"({"type":"bake","settings":{"low":[0,-1,0],"high":[8,5,8],"cell_size":0.5,"cell_height":0.125,"radius":0.25,"height":1.25,"max_step":0.25,"max_slope":1.4,"representation":"polygons"},"triangles":[[[0,0,0],[0,0,8],[8,0,8]],[[0,0,0],[8,0,8],[8,0,0]],[[0,1.75,0],[0,1.75,8],[8,1.75,8]],[[0,1.75,0],[8,1.75,8],[8,1.75,0]]]})","1.5 2.26 1.5");
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_attach","agent":"a0","asset":"walkable","movement":{"body":"walker0","skin":0.01,"slope_angle":1.4}})")));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,1.5]})")));
    auto* runtime=scene3d_runtime(root);ASSERT_TRUE(scene3d_runtime_step(runtime,3));Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    EXPECT_STREQ(ItemReader(result.to_const()).asMap().get("status").cstring(),"unreachable");
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,1.75,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(runtime,60));result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"arrived")<<read.get("diagnostic").cstring();EXPECT_NEAR(read.get("position").asArray().get(1).asFloat(),1.75,1e-5);
}
TEST_F(Scene3dAgentTest, NavigationAgentsRejectBadCommandsAndCompetingBodyWritersAtomically) {
    agent_stage();RootFrame roots(1);Rooted<Item> initial(roots,attach_agent());ASSERT_FALSE(item_is_error(initial.get()));
    auto generation=ItemReader(initial.get().to_const()).asMap().get("generation").asInt();
    EXPECT_TRUE(item_is_error(attach_agent("a1")));EXPECT_TRUE(item_is_error(attach_agent()));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6,0,1.5]})")));
    Item before=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto current=ItemReader(before.to_const()).asMap().get("generation").asInt();EXPECT_GT(current,generation);
    EXPECT_TRUE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[1,2]})")));
    EXPECT_TRUE(item_is_error(agent_command(R"({"operation":"navigation_agent_cancel","agent":"a0","generation":1.5})")));
    Item after=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(after.to_const()).asMap();
    EXPECT_EQ(read.get("generation").asInt(),current);EXPECT_STREQ(read.get("status").cstring(),"queued");EXPECT_NEAR(read.get("target").asArray().get(0).asFloat(),6,1e-12);
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_cancel","agent":"a0"})")));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_release","agent":"a0"})")));
    EXPECT_FALSE(scene3d_navigation_has_agents(scene3d_navigation(root)));EXPECT_FALSE(item_is_error(attach_agent("replacement")));
}
TEST_F(Scene3dAgentTest, NavigationAgentsRepathAfterWorldAndAssetChangesAndRetainCameraPaths) {
    auto* asset=agent_stage();ASSERT_FALSE(item_is_error(attach_agent()));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6,0,1.5]})")));
    auto* runtime=scene3d_runtime(root);ASSERT_TRUE(scene3d_runtime_step(runtime,1));Item first=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    int64_t path=ItemReader(first.to_const()).asMap().get("path_generation").asInt();
    attr(camera,"fov","70");ASSERT_TRUE(scene3d_runtime_step(runtime,1));Item camera_read=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    EXPECT_EQ(ItemReader(camera_read.to_const()).asMap().get("path_generation").asInt(),path);
    auto* physics=scene3d_physics(root);PhysicsState world={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(physics,0,&world,&error));
    PhysicsCommand teleport={};teleport.kind=PHYSICS_TELEPORT;teleport.body=world.bodies[1].id;teleport.pose=world.bodies[1].pose;teleport.pose.position={2,.51,1.5};
    ASSERT_TRUE(scene3d_physics_apply(physics,&teleport,1,&error));ASSERT_TRUE(scene3d_runtime_step(runtime,1));Item moved=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    int64_t moved_path=ItemReader(moved.to_const()).asMap().get("path_generation").asInt();EXPECT_GT(moved_path,path);
    attr(asset,"revision","1");ASSERT_TRUE(scene3d_runtime_step(runtime,1));Item edited=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(edited.to_const()).asMap();
    EXPECT_GT(read.get("path_generation").asInt(),moved_path);EXPECT_EQ(read.get("queries").asInt(),3);
    scene3d_release_subtree(root);EXPECT_EQ(scene3d_navigation(root),nullptr);EXPECT_EQ(scene3d_runtime(root),nullptr);
}
TEST_F(Scene3dAgentTest, NavigationAgentsRotateTheBoundedPathBudgetWithoutStarvation) {
    agent_stage(6);
    for(unsigned i=0;i<6;i++) {
        char id[32],body[32],request[160];snprintf(id,sizeof(id),"a%u",i);snprintf(body,sizeof(body),"walker%u",i);ASSERT_FALSE(item_is_error(attach_agent(id,body)));
        snprintf(request,sizeof(request),R"({"operation":"navigation_agent_target","agent":"%s","target":[6,0,5]})",id);ASSERT_FALSE(item_is_error(agent_command(request)));
    }
    auto* runtime=scene3d_runtime(root);ASSERT_TRUE(scene3d_runtime_step(runtime,1));unsigned planned=0;
    for(unsigned i=0;i<6;i++){char request[128];snprintf(request,sizeof(request),R"({"operation":"navigation_agent_read","agent":"a%u"})",i);Item read=agent_command(request);planned+=ItemReader(read.to_const()).asMap().get("queries").asInt()!=0;}EXPECT_EQ(planned,4u);
    ASSERT_TRUE(scene3d_runtime_step(runtime,1));
    for(unsigned i=0;i<6;i++){char request[128];snprintf(request,sizeof(request),R"({"operation":"navigation_agent_read","agent":"a%u"})",i);Item read=agent_command(request);EXPECT_EQ(ItemReader(read.to_const()).asMap().get("queries").asInt(),1);}
}
TEST_F(Scene3dAgentTest, NavigationAgentsRequireActualCapsuleClearanceAndNeverSnapAnOutsideFoot) {
    agent_stage();
    EXPECT_TRUE(item_is_error(agent_command(R"({"operation":"navigation_agent_attach","agent":"wide","asset":"walkable","movement":{"body":"walker0","skin":0.1},"options":{"radius":0.01}})")));
    EXPECT_TRUE(item_is_error(agent_command(R"({"operation":"navigation_agent_attach","agent":"short-step","asset":"walkable","movement":{"body":"walker0","skin":0.01,"step_height":0.1}})")));
    ASSERT_FALSE(item_is_error(attach_agent()));auto* physics=scene3d_physics(root);PhysicsState world={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(physics,0,&world,&error));
    PhysicsCommand command={};command.kind=PHYSICS_TELEPORT;command.body=world.bodies[1].id;command.pose=world.bodies[1].pose;command.pose.position.x=.1;ASSERT_TRUE(scene3d_physics_apply(physics,&command,1,&error));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6,0,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),2));Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"off_surface");EXPECT_NEAR(read.get("position").asArray().get(0).asFloat(),.1,1e-12);
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&world,&error));EXPECT_NEAR(world.bodies[1].pose.position.x,.1,1e-12);
}

TEST_F(Scene3dTest, NavigationAgentsScriptCommandsQueueOwnedPathAndArrivalEvents) {
    ASSERT_NE(load_page("test/scene3d/navigation-agents.html"),nullptr);
    ASSERT_FALSE(item_is_error(run_js("typeof agentRequest==='function'")));EXPECT_TRUE(ItemReader(run_js("typeof agentRequest==='function'").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("agentRequest('attach')")));pump_js();EXPECT_TRUE(ItemReader(run_js("agentState.status==='idle'&&agentState.generation>0").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("agentRequest('configure')")));
    pump_js();
    EXPECT_TRUE(
        ItemReader(run_js("agentState.avoidance.priority===0.75&&agentState.avoidance.time_horizon===1.5").to_const())
            .asBool());
    ASSERT_FALSE(item_is_error(run_js("agentRequest('target')")));pump_js();EXPECT_TRUE(ItemReader(run_js("agentState.status==='queued'&&agentState.pending").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("agentRequest('step')")));pump_js();ASSERT_FALSE(item_is_error(run_js("agentRequest('read')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("agentState.status==='arrived'&&agentState.queries===1&&Math.abs(agentState.position[0]-6.5)<=.05").to_const()).asBool());
    EXPECT_TRUE(ItemReader(run_js("agentEvents.filter(e=>e.type==='navigationpathchanged').length===1&&agentEvents.filter(e=>e.type==='navigationarrived').length===1").to_const()).asBool());
    ASSERT_FALSE(item_is_error(run_js("globalThis.capturedPath=agentEvents.find(e=>e.type==='navigationpathchanged').detail;agentRequest('release')")));pump_js();
    EXPECT_TRUE(ItemReader(run_js("agentState===true&&capturedPath.agent==='a0'&&capturedPath.path_generation>0&&capturedPath.target[2]===6.5").to_const()).asBool());
}

TEST_F(Scene3dAgentTest, NavigationAgentsWaitForRealLinkArrivalAndRejectStaleAcknowledgements) {
    auto* asset=agent_stage();attr(asset,"data",R"({"type":"bake","settings":{"low":[0,-1,0],"high":[8,4,8],"cell_size":0.5,"cell_height":0.125,"radius":0.25,"height":1.25,"max_step":0.25,"representation":"polygons"},"triangles":[[[0,0,0],[0,0,8],[3,0,8]],[[0,0,0],[3,0,8],[3,0,0]],[[5,0,0],[5,0,8],[8,0,8]],[[5,0,0],[8,0,8],[8,0,0]]],"links":[{"id":"gap","kind":"jump","start":[2.25,0,1.5],"end":[5.75,0,1.5],"width":1,"height":2,"duration":0.4}]})");
    ASSERT_FALSE(item_is_error(attach_agent()));ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,1.5]})")));
    auto* runtime=scene3d_runtime(root);ASSERT_TRUE(scene3d_runtime_step(runtime,20));RootFrame roots(1);Rooted<Item> result(roots,agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})"));
    auto read=ItemReader(result.get().to_const()).asMap();ASSERT_STREQ(read.get("status").cstring(),"action")<<read.get("diagnostic").cstring();auto action=read.get("action").asMap();
    EXPECT_STREQ(action.get("name").cstring(),"gap");EXPECT_STREQ(action.get("kind").cstring(),"jump");EXPECT_NEAR(action.get("duration").asFloat(),.4,1e-12);
    int64_t path=read.get("path_generation").asInt(),link=action.get("id").asInt();char request[256];
    snprintf(request,sizeof(request),R"({"operation":"navigation_agent_link_complete","agent":"a0","path_generation":%lld,"action":%lld})",(long long)path,(long long)link);
    EXPECT_TRUE(item_is_error(agent_command(request)));
    auto* physics=scene3d_physics(root);PhysicsState world={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(physics,0,&world,&error));
    PhysicsCommand arrival={};arrival.kind=PHYSICS_TARGET;arrival.body=world.bodies[1].id;arrival.pose=world.bodies[1].pose;arrival.pose.position={5.75,.51,1.5};
    ASSERT_TRUE(scene3d_physics_apply(physics,&arrival,1,&error));ASSERT_TRUE(scene3d_physics_advance(physics,1,&world,&error));
    result.set(agent_command(request));ASSERT_FALSE(item_is_error(result.get()));
    EXPECT_NEAR(ItemReader(result.get().to_const()).asMap().get("navigation_position").asArray().get(0).asFloat(),5.75,1e-12);
    ASSERT_TRUE(scene3d_runtime_step(runtime,20));result.set(agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})"));
    EXPECT_STREQ(ItemReader(result.get().to_const()).asMap().get("status").cstring(),"arrived")<<ItemReader(result.get().to_const()).asMap().get("diagnostic").cstring();EXPECT_TRUE(item_is_error(agent_command(request)));
}
TEST_F(Scene3dAgentTest, NavigationAgentsRespectPhysicsWallsAndDetectStalledAchievedMotion) {
    agent_stage();auto* wall=element("rigid-body",root);attr(wall,"id","wall");attr(wall,"type","fixed");attr(wall,"position","3.5 1 4");
    auto* shape=element("collider",wall);attr(shape,"id","wall-shape");attr(shape,"shape","box");attr(shape,"size",".1 2 8");
    ASSERT_FALSE(item_is_error(attach_agent()));ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),50));Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"stuck")<<read.get("diagnostic").cstring();EXPECT_LT(read.get("position").asArray().get(0).asFloat(),3.25);
}
TEST_F(Scene3dAgentTest, NavigationAgentsRejectRecoveryTargetsOutsideTheBakedDomain) {
    agent_stage();auto* wall=element("rigid-body",root);attr(wall,"id","wall");attr(wall,"type","fixed");attr(wall,"position",".7 1 4");
    auto* shape=element("collider",wall);attr(shape,"id","wall-shape");attr(shape,"shape","box");attr(shape,"size",".1 2 8");
    ASSERT_FALSE(item_is_error(attach_agent()));auto* physics=scene3d_physics(root);PhysicsState world={};PhysicsError error={};ASSERT_TRUE(scene3d_physics_advance(physics,0,&world,&error));
    PhysicsCommand command={};command.kind=PHYSICS_TELEPORT;command.body=world.bodies[1].id;command.pose=world.bodies[1].pose;command.pose.position={.55,.51,1.5};ASSERT_TRUE(scene3d_physics_apply(physics,&command,1,&error));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6.5,0,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),2));Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"blocked");EXPECT_STREQ(read.get("diagnostic").cstring(),"navigation agent: controller target leaves the baked domain");
    ASSERT_TRUE(scene3d_physics_advance(physics,0,&world,&error));EXPECT_NEAR(world.bodies[1].pose.position.x,.55,1e-12);
}

TEST_F(Scene3dAgentTest, NavigationAgentsExposeExhaustedQueriesWithoutMovingTheBody) {
    agent_stage();ASSERT_FALSE(item_is_error(attach_agent("a0","walker0",R"({"max_projection_tests":0})")));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6,0,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),3));Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"budget_exhausted");EXPECT_EQ(read.get("queries").asInt(),1);EXPECT_NEAR(read.get("position").asArray().get(0).asFloat(),1.5,1e-12);
}

TEST_F(Scene3dAgentTest, NavigationAgentsAdmitTheControllersSmallSkinPrecisionProfile) {
    agent_stage();
    for(DomNode* node=root->first_child;node;node=node->next_sibling)if(node->is_element()) {
        const char* id=scene3d_text(node->as_element(),"id");if(id&&!strcmp(id,"walker0"))attr(node->as_element(),"position","1.5 .500005 1.5");
    }
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_attach","agent":"a0","asset":"walkable","movement":{"body":"walker0","skin":0.000005}})")));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[2.5,0,1.5]})")));
    ASSERT_TRUE(scene3d_runtime_step(scene3d_runtime(root),30));Item result=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(result.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"arrived")<<read.get("diagnostic").cstring();
}

TEST_F(Scene3dAgentTest, NavigationAgentsDoNotHijackReusedBodyIdsAndFollowExplicitRebuildRefs) {
    agent_stage();ASSERT_FALSE(item_is_error(attach_agent()));
    ASSERT_FALSE(item_is_error(agent_command(R"({"operation":"navigation_agent_target","agent":"a0","target":[6,0,1.5]})")));
    auto* runtime=scene3d_runtime(root);ASSERT_TRUE(scene3d_runtime_step(runtime,1));Item initial=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");
    int64_t path=ItemReader(initial.to_const()).asMap().get("path_generation").asInt();DomElement* original=nullptr;
    for(DomNode* node=root->first_child;node;node=node->next_sibling)if(node->is_element()) {
        const char* id=scene3d_text(node->as_element(),"id");if(id&&!strcmp(id,"walker0"))original=node->as_element();
    }
    ASSERT_NE(original,nullptr);ASSERT_TRUE(root->remove_child(original));mutated();
    ASSERT_TRUE(scene3d_runtime_step(runtime,1));Item missing=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");EXPECT_STREQ(ItemReader(missing.to_const()).asMap().get("status").cstring(),"invalid");
    auto* replacement=element("rigid-body",root);attr(replacement,"id","walker0");attr(replacement,"type","kinematic-position");attr(replacement,"position","1.5 .51 1.5");
    auto* shape=element("collider",replacement);attr(shape,"id","capsule0");attr(shape,"shape","capsule");attr(shape,"radius",".2");attr(shape,"height",".6");
    ASSERT_TRUE(scene3d_runtime_step(runtime,1));Item reused=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");EXPECT_STREQ(ItemReader(reused.to_const()).asMap().get("status").cstring(),"invalid");
    scene3d_follow_rebuild(&doc,original,replacement);ASSERT_TRUE(scene3d_runtime_step(runtime,1));Item followed=agent_command(R"({"operation":"navigation_agent_read","agent":"a0"})");auto read=ItemReader(followed.to_const()).asMap();
    EXPECT_STREQ(read.get("status").cstring(),"moving")<<read.get("diagnostic").cstring();EXPECT_GT(read.get("path_generation").asInt(),path);
}

TEST_F(Scene3dTest, DisplaySpaceBlendMatchesEncodedSourceAndRestoresLinearDrawState) {
    attr(root, "background", "#d7e4e0");
    DomElement* first = mesh("plane", "#3d747c");
    attr(first, "position", "-1 0 0");
    DomElement* display = first->last_child->as_element();
    attr(display, "transparent", "true"); attr(display, "opacity", ".5"); attr(display, "blend-space", "srgb");
    DomElement* second = mesh("plane", "#3d747c");
    attr(second, "position", "1 0 0");
    DomElement* linear = second->last_child->as_element();
    attr(linear, "transparent", "true"); attr(linear, "opacity", ".5");
    ImageSurface* image = snapshot(); ASSERT_NE(image, nullptr);
    pixel(image, 48, 64, 138, 172, 174); pixel(image, 80, 64, 162, 183, 183);
    attr(root, "background", "#000000"); image = snapshot(); ASSERT_NE(image, nullptr);
    pixel(image, 48, 64, 31, 58, 62);
    attr(root, "background", "#ffffff"); image = snapshot(); ASSERT_NE(image, nullptr);
    pixel(image, 48, 64, 158, 185, 189);
    scene3d_context_lost(root); pixel(snapshot(), 48, 64, 158, 185, 189);
    attr(root, "background", "transparent");
    EXPECT_EQ(scene3d_snapshot(root, &ui, 128, 128, 1), nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root), "opaque scene background"), nullptr);
    attr(root, "background", "#ffffff"); attr(display, "blend-space", "unknown");
    EXPECT_EQ(scene3d_snapshot(root, &ui, 128, 128, 1), nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root), "invalid material blend space"), nullptr);
    attr(display, "blend-space", "srgb"); attr(display, "type", "shader");
    EXPECT_EQ(scene3d_snapshot(root, &ui, 128, 128, 1), nullptr);
    EXPECT_NE(strstr(scene3d_diagnostic(root), "not supported by shader materials"), nullptr);
}
