#include "scene3d_control_adapter.hpp"
#include "radiant_dom_bridge.hpp"
#include "radiant/event.hpp"
#include "lib/memtrack.h"
#include "scene3d_animation_adapter.hpp"
#include "scene3d_audio_adapter.hpp"
#include "scene3d_particles_adapter.hpp"
#include "scene3d_physics_adapter.hpp"
#include "scene3d_navigation_adapter.hpp"
#include "radiant/scene3d/scene3d.hpp"
#include "radiant/scene3d/scene3d_control_access.hpp"
#include "radiant/scene3d/scene3d_source.hpp"
#include "radiant/scene3d/scene3d_physics.hpp"
#include "radiant/scene3d/scene3d_animation.hpp"
#include "radiant/animation_mixer.hpp"
#include "radiant/scene3d/scene3d_audio.hpp"
#include "lambda/core/mark_reader.hpp"
#include "lambda/core/physics_scene.hpp"
#include "../../runtime/lambda-error.h"
#include "../../runtime/lambda-root-frame.hpp"
#include <math.h>
#include <string.h>

Item scene3d_physics_control(DomElement* root, Item request) {
    RootFrame roots(1);
    Rooted<Item> command(roots, request);
    Scene3dEntry* entry = scene3d_control_open(root);
    if (!entry)
        return ItemNull;
    if (!scene3d_control_prepare_services(entry, root))
        return ItemError;
    return scene3d_physics_operate(scene3d_control_services(entry).physics, command.get());
}

void to_repaint();

static Item scene3d_submit_poses(Scene3dEntry* entry, DomElement* root, const MapReader& request) {
    const auto nodes = request.get("nodes").asArray();
    const auto values = request.get("values").asArray();
    const int64_t count = nodes.length();
    if (!nodes.isValid() || !values.isValid() || count < 0 || count > 8192 || values.length() < count * 8)
        return (Item){.item = ITEM_FALSE};
    if (count == 0) return (Item){.item = ITEM_TRUE};
    auto* updates = (Scene3dPoseUpdate*)mem_alloc(count * sizeof(Scene3dPoseUpdate), MEM_CAT_RENDER);
    if (!updates) return (Item){.item = ITEM_FALSE};
    bool valid = true;
    for (int64_t i = 0; i < count && valid; i++) {
        auto* node = static_cast<DomNode*>(radiant_dom_unwrap_node(nodes.get(i).item()));
        updates[i].node = node && node->is_element() ? node->as_element() : nullptr;
        for (int j = 0; j < 8; j++) {
            double value;
            if (!physics_scene_real(values.get(i * 8 + j), NAN, &value) || !isfinite((float)value)) {
                valid = false;
                break;
            }
            updates[i].values[j] = (float)value;
        }
    }
    valid = valid && scene3d_control_pose_batch(entry, root, updates, count);
    mem_free(updates);
    if (valid) {
        doc_state_mark_dirty(root->doc->state);
        to_repaint();
    }
    return (Item){.item = valid ? ITEM_TRUE : ITEM_FALSE};
}

static Item scene3d_submit_instances(Scene3dEntry* entry, DomElement* root, const MapReader& request) {
    Item data = request.get("values").item();
    auto* node = static_cast<DomNode*>(radiant_dom_unwrap_node(request.get("node").item()));
    const auto count = request.get("count").asInt();
    if (get_type_id(data) != LMD_TYPE_ARRAY_NUM || !node || !node->is_element() ||
        count <= 0 || count > 16384)
        return (Item){.item = ITEM_FALSE};
    auto* array = data.array_num;
    int64_t shape[LAMBDA_ARRAY_NUM_MAX_NDIM], strides[LAMBDA_ARRAY_NUM_MAX_NDIM];
    if (array->get_elem_type() != ELEM_FLOAT32 || array_num_get_shape_strides(array, shape, strides) != 1 || strides[0] != 1)
        return (Item){.item = ITEM_FALSE};
    bool valid = scene3d_control_instance_stream(entry, root, node->as_element(), (unsigned)count,
                                                (const float*)array->data, (size_t)shape[0]);
    if (valid) {
        doc_state_mark_dirty(root->doc->state);
        to_repaint();
    }
    return (Item){.item = valid ? ITEM_TRUE : ITEM_FALSE};
}


static Item scene3d_manual_control(Scene3dEntry* entry, DomElement* root, const MapReader& req, const char* op) {
    const Item no = (Item){.item = ITEM_FALSE};
    auto count = req.get("count");
    if (!count.isInt() || count.asInt() <= 0 || count.asInt() > 262144) return no;
    unsigned n = (unsigned)count.asInt();
    bool valid = false;
    if (!strcmp(op, "simulation_steps")) {
        auto stages = req.get("passes").asArray();
        auto steps = req.get("steps");
        if (!stages.isValid() || stages.length() < 1 || stages.length() > 8 || n > 65536 || !steps.isInt() ||
            steps.asInt() < 1 || steps.asInt() > 240) return no;
        const char* passes[8];
        for (int i = 0; i < stages.length(); ++i)
            if (!(passes[i] = scene3d_command_name(stages.get(i)))) return no;
        valid = scene3d_control_steps(entry, passes, stages.length(), steps.asInt(), n);
    } else {
        const char* id = scene3d_command_name(req.get("id"));
        const char* field = scene3d_command_name(req.get("field"));
        auto first = req.get("first");
        if (!id || !field || !first.isInt() || first.asInt() < 0 || first.asInt() > 4096 * 4096) return no;
        unsigned start = first.asInt();
        if (!strcmp(op, "simulation_read")) {
            // Copy names before allocating the result, which can move the request.
            char sim_id[128], variable[128];
            if (strlen(id) >= sizeof(sim_id) || strlen(field) >= sizeof(variable)) return no;
            strcpy(sim_id, id); strcpy(variable, field);
            auto* out = array_num_new(ELEM_FLOAT32, 4 * n);
            if (!out || !scene3d_control_records(entry, sim_id, variable, start, n, (float*)out->data, false)) return no;
            return (Item){.array_num = out};
        }
        Item data = req.get("values").item();
        if (get_type_id(data) != LMD_TYPE_ARRAY_NUM) return no;
        auto* array = data.array_num;
        int64_t shape[LAMBDA_ARRAY_NUM_MAX_NDIM], strides[LAMBDA_ARRAY_NUM_MAX_NDIM];
        if (array->get_elem_type() != ELEM_FLOAT32 || array_num_get_shape_strides(array, shape, strides) != 1 ||
            strides[0] != 1 || shape[0] != 4 * n) return no;
        valid = scene3d_control_records(entry, id, field, start, n, (float*)array->data, true);
    }
    if (valid) {
        doc_state_mark_dirty(root->doc->state);
        to_repaint();
    }
    return (Item){.item = valid ? ITEM_TRUE : ITEM_FALSE};
}

Item scene3d_control(DomElement* root, Item request) {
    // preparing animation can queue GC-allocating events; retain the command across that handoff (D6.3.3).
    RootFrame roots(1);
    Rooted<Item> command(roots, request);
    auto* entry = scene3d_control_open(root);
    if (!entry)
        return ItemError;
    auto operation = ItemReader(command.get().to_const()).asMap().get("operation");
    const char* op = operation.isString()   ? operation.asString()->chars
                     : operation.isSymbol() ? operation.asSymbol()->chars
                                            : nullptr;
    if (op && (!strcmp(op, "simulation_steps") || !strcmp(op, "simulation_read") || !strcmp(op, "simulation_write")))
        return scene3d_manual_control(entry, root, ItemReader(command.get().to_const()).asMap(), op);
    if (op && !strcmp(op, "instance_stream"))
        return scene3d_submit_instances(entry, root, ItemReader(command.get().to_const()).asMap());
    if (op && !strcmp(op, "pose_batch"))
        return scene3d_submit_poses(entry, root, ItemReader(command.get().to_const()).asMap());
    if (op && !strncmp(op, "audio_", 6)) {
        const char* action = scene3d_command_name(ItemReader(command.get().to_const()).asMap().get("payload").asMap().get("action"));
        auto payload = ItemReader(command.get().to_const()).asMap().get("payload").asMap();
        bool release = !strcmp(op, "audio_clip_drop") || !strcmp(op, "audio_cues_cancel") ||
            !strcmp(op, "audio_provider_read") || (!strcmp(op, "audio_provider_route") && payload.get("bus").isNull()) ||
            !strncmp(op, "audio_render_", 13) || (!strcmp(op, "audio_command") && action &&
            (!strcmp(action, "stop") || !strcmp(action, "pause")));
        // invalid authored edits must still allow the caller to silence and release admitted players.
        if (!scene3d_control_prepare_audio(entry, root) || (!release && !scene3d_control_prepare_services(entry, root))) return ItemError;
        return scene3d_audio_operate(scene3d_control_services(entry).audio, command.get());
    }
    if (op && !strncmp(op, "navigation_", 11)) {
        if (!strncmp(op, "navigation_agent_", 17) && !scene3d_control_prepare_services(entry, root))
            return ItemError;
        auto* navigation = scene3d_control_navigation(entry, root);
        return navigation ? scene3d_navigation_operate(navigation, root, command.get()) : ItemError;
    }
    if (!scene3d_control_prepare_services(entry, root))
        return ItemError;
    if (op && !strcmp(op, "particle_read"))
        return scene3d_particles_snapshot(scene3d_control_services(entry).particles);
    if (op && !strcmp(op, "particle_commands"))
        return scene3d_particles_commands(scene3d_control_services(entry).particles, ItemReader(command.get().to_const()).asMap().get("batch").item());
    if (op && !strcmp(op, "particle_trail_read"))
        return scene3d_particles_trail_read(scene3d_control_services(entry).particles, command.get());
    if (op && (!strcmp(op, "particle_events_read") || !strcmp(op, "particle_events_ack")))
        return scene3d_particles_events(scene3d_control_services(entry).particles, command.get());

    if (op && !strcmp(op, "animation_read"))
        return scene3d_animation_snapshot(scene3d_control_services(entry).animation);
    if (op && (!strcmp(op, "animation_pause") || !strcmp(op, "animation_seek") || !strcmp(op, "animation_play"))) {
        auto* animation = scene3d_control_services(entry).animation;
        auto fields = ItemReader(command.get().to_const()).asMap();
        bool valid = false;
        // Independent animation controls must not pause or rewind the scene's shared clock.
        if (!strcmp(op, "animation_pause")) valid = scene3d_animation_automatic(animation, false);
        else if (!strcmp(op, "animation_seek")) {
            double seconds;
            valid = physics_scene_real(fields.get("seconds"), NAN, &seconds) && scene3d_animation_seek(animation, seconds);
        } else {
            const char* clip = scene3d_command_name(fields.get("clip"));
            auto* action = clip ? scene3d_animation_action(animation, clip) : nullptr;
            valid = action && animation_action_play(action) && scene3d_animation_automatic(animation, true);
        }
        if (!valid) return err2it_or_error(err_create_heap(ERR_INVALID_OPERATION, "scene3d: invalid independent animation control", nullptr));
        return ItemNull;
    }
    if (op && !strcmp(op, "animation_commands"))
        return scene3d_animation_commands(scene3d_control_services(entry).animation,
                                          ItemReader(command.get().to_const()).asMap().get("batch").item());
    if (op && !strcmp(op, "animation_replay_events"))
        return scene3d_animation_replay_events(scene3d_control_services(entry).animation, scene3d_control_services(entry).physics, command.get());
    if (op && (!strcmp(op, "seek") || !strcmp(op, "reset"))) {
        double seconds = 0;
        bool valid = strcmp(op, "seek") ||
                     physics_scene_real(ItemReader(command.get().to_const()).asMap().get("seconds"), NAN, &seconds);
        size_t selected;
        if (!valid || !scene3d_runtime_tick_index(scene3d_control_services(entry).runtime, seconds, &selected))
            return err2it_or_error(err_create_heap(
                ERR_INVALID_OPERATION, "scene3d seek: requires a fixed-tick boundary within 100000 ticks", nullptr));
        if (!scene3d_seek(root, selected))
            return ItemError;
        // return the selected state directly; command readers consume authored maps, not result VMaps.
        return scene3d_runtime_snapshot(scene3d_control_services(entry).runtime);
    }
    // an explicit scene play starts its prepared services, including an authored paused physics world.
    if (op && !strcmp(op, "play") &&
        (!scene3d_physics_play(scene3d_control_services(entry).physics, true) || !scene3d_animation_automatic(scene3d_control_services(entry).animation, true)))
        return ItemError;
    RootFrame result_roots(1);
    Rooted<Item> result(result_roots, scene3d_runtime_operate(scene3d_control_services(entry).runtime, command.get()));
    if (!item_is_error(result.get()) && op && (!strcmp(op, "play") || !strcmp(op, "pause") || !strcmp(op, "time_scale") || !strcmp(op, "step")) &&
        scene3d_audio_sample(scene3d_control_services(entry).audio, scene3d_runtime_sampled_time(scene3d_control_services(entry).runtime))) return ItemError;
    return result.get();
}
