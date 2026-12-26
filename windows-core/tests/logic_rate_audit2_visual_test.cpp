// SPDX-License-Identifier: GPL-3.0-or-later
// Appended by test_logic_rate_audit2_visual.py after production-emitted operations.
// This models the audited local arithmetic and latch behavior, not guest callbacks.

static void select_step(unsigned rate, unsigned substep) {
    core::active_logic_rate=rate;
    core::active_logic_aligned=substep%rate==0;
    core::logic_counter_remainder[2]=substep ? (substep-1)%rate : 0;
}

static void integer_camera_and_hud() {
    for(unsigned rate : {1u,2u,3u,4u}) {
        VisualContext camera{},hud{},truncated{};
        int elapsed=0,remaining=25;
        truncated.integer_store=25;
        unsigned evaluations=0;
        for(unsigned substep=1;substep<=32*rate;++substep) {
            select_step(rate,substep);
            camera.raw_integer=hud.raw_integer=uint64_t(1.0/rate);
            camera_tick(camera);hud_subtract_tick(hud);
            elapsed+=int(camera.r10.u32);
            if(remaining>0)remaining-=int(hud.r8.u32);
            truncated.input=std::fmax(0.0,double(truncated.integer_store)-1.0/rate);
            hud_truncated_store(truncated);
            ++evaluations;
            assert(elapsed==int(substep/rate));
            assert(remaining==std::max(0,25-int(substep/rate)));
            assert(truncated.integer_store==remaining);
        }
        assert(evaluations==32*rate); // camera/UI evaluation was not rate-gated
        // A caller that continues dispatching HUD while gameplay is paused must
        // preserve its nominal clock76 countdown cadence; native call suppression
        // is not modeled here and would naturally stop these local operations.
        remaining=25;truncated.integer_store=25;
        for(unsigned substep=1;substep<=32*rate;++substep) {
            select_step(rate,substep);core::active_logic_aligned=false;
            hud.raw_integer=uint64_t(1.0/rate);hud_subtract_tick(hud);
            if(remaining>0)remaining-=int(hud.r8.u32);
            truncated.input=std::fmax(0.0,double(truncated.integer_store)-1.0/rate);
            hud_truncated_store(truncated);
            assert(remaining==std::max(0,25-int(substep/rate)));
            assert(truncated.integer_store==remaining);
        }
        // x1 must execute its original operation even outside an aligned epoch.
        select_step(1,1);core::active_logic_aligned=false;
        camera.raw_integer=7;camera_tick(camera);assert(camera.r10.u32==7);
        truncated.input=13.75;hud_truncated_store(truncated);assert(truncated.integer_store==13);
    }
}

struct TimelineModel {
    float accumulator=0;
    int previous_floor=0,frame=0,length=7;
    bool wraps=true;
    unsigned evaluations=0,ticks=0,events=0,cursor_resets=0;
    uintptr_t script_latch=0;
    std::vector<unsigned> emitted_frames;
    void step(float speed) {
        // 824AE2A0 evaluates first, then invokes the isolated advance wrapper.
        // Its transform-cache reset does not clear the command12 latch200.
        ++evaluations;
        const uintptr_t script=uintptr_t(0x1000+frame*16);
        if(script_latch!=script) {
            ++events;emitted_frames.push_back(unsigned(frame));script_latch=script;
        }
        VisualContext ctx{};timeline_advance(ctx);
        if(ctx.advance) {
          accumulator=float(double(accumulator)+speed); // original guest fadds
          const int next=int(std::floor(accumulator));
          if(next!=previous_floor) {
            previous_floor=next;
            ++ticks;
            if(frame+1<length)++frame;
            else if(wraps)frame=0;
            // The tick clears latch200; frame0 resets cursor arrays.
            script_latch=0;
            if(frame==0)++cursor_resets;
          }
        }
    }
};

static TimelineModel timeline_run(unsigned rate,float speed,bool wraps=true) {
    TimelineModel model;model.wraps=wraps;
    select_step(1,1);model.step(0); // preexisting frame-zero evaluation
    for(unsigned step=1;step<=24*rate;++step) {select_step(rate,step);model.step(speed);}
    return model;
}

static void timeline_and_one_shot_latch() {
    for(float speed : {-2.0f,-0.5f,0.0f,0.25f,0.5f,0.75f,1.0f,1.5f,2.0f,3.0f}) {
        for(bool wraps : {false,true}) {
            auto baseline=timeline_run(1,speed,wraps);
            for(unsigned rate : {2u,3u,4u}) {
                auto divided=timeline_run(rate,speed,wraps);
                assert(divided.accumulator==baseline.accumulator);
                assert(divided.ticks==baseline.ticks);
                assert(divided.frame==baseline.frame);
                assert(baseline.emitted_frames==divided.emitted_frames);
                assert(divided.cursor_resets==baseline.cursor_resets);
                assert(divided.evaluations-1==(baseline.evaluations-1)*rate);
                // Compare bytes of the timing state at every nominal boundary,
                // including paused gameplay: clock76 still advances UI playback.
                TimelineModel one,many;one.wraps=many.wraps=wraps;
                select_step(1,1);one.step(0);many.step(0);
                for(unsigned frame=0;frame<24;++frame) {
                    select_step(1,1);one.step(speed);
                    for(unsigned substep=1;substep<=rate;++substep) {
                        select_step(rate,substep);
                        core::active_logic_aligned=false; // paused gameplay
                        many.step(speed);
                    }
                    const std::array<uint32_t,7> a={std::bit_cast<uint32_t>(one.accumulator),
                        uint32_t(one.previous_floor),uint32_t(one.frame),one.ticks,one.events,
                        one.cursor_resets,uint32_t(one.script_latch)};
                    const std::array<uint32_t,7> b={std::bit_cast<uint32_t>(many.accumulator),
                        uint32_t(many.previous_floor),uint32_t(many.frame),many.ticks,many.events,
                        many.cursor_resets,uint32_t(many.script_latch)};
                    assert(std::memcmp(a.data(),b.data(),sizeof(a))==0);
                    assert(one.emitted_frames==many.emitted_frames);
                }
            }
        }
    }
    // Regresses the rejected speed-division approach, which produced48 ticks.
    const auto fast1=timeline_run(1,2.0f),fast2=timeline_run(2,2.0f);
    assert(fast1.ticks==24 && fast2.ticks==24);
    const auto thirds=timeline_run(3,1.0f);
    assert(std::fabs(thirds.accumulator-24.0f)<0.0001f);
    assert(thirds.evaluations==73 && thirds.ticks==24);
    // Evaluations alone must not replay command12 after cache resets.
    TimelineModel paused;
    select_step(2,1);for(unsigned i=0;i<20;++i)paused.step(0);
    assert(paused.events==1 && paused.ticks==0 && paused.evaluations==20);
}

static void draw_counter_phase() {
    for(unsigned rate : {1u,2u,3u,4u}) {
        for(uint32_t anchor : {0u,111u,0xFFFFFFF0u}) {
            select_step(rate,0);
            core::logic_counter_source[2]=anchor;
            core::logic_counter_value[2]=anchor;
            core::logic_counter_remainder[2]=0;
            unsigned draws_a=0,draws_b=0;
            for(unsigned step=1;step<=32*rate;++step) {
                select_step(rate,step);
                // This fixture leaves publication at anchor and supplies the
                // complete raw delta, so it must not also add a remainder.
                core::logic_counter_remainder[2]=0;
                VisualContext a{},b{};a.raw_integer=b.raw_integer=uint32_t(anchor+step);
                render_angle_a(a);++draws_a;render_angle_b(b);++draws_b;
                const uint32_t expected=anchor+step/rate;
                assert(a.r7.u32==expected && b.r7.u32==expected);
            }
            assert(draws_a==32*rate && draws_b==draws_a);
        }
    }
}

static void scalar_tween_duration_and_endpoint() {
    for(unsigned rate : {1u,2u,3u,4u}) {
        for(float step : {-0.25f,0.0f,0.5f}) {
            float position=3,elapsed=0;
            const float duration=12,endpoint=3+12*step;
            bool active=true;
            for(unsigned substep=1;substep<=16*rate;++substep) {
                select_step(rate,substep);
                if(active) {
                    VisualContext ctx{};ctx.input=step;scalar_step(ctx);
                    position=float(double(position)+ctx.f12.f64);
                    elapsed=float(double(elapsed)+1.0/rate);
                    if(elapsed>=duration) {position=endpoint;active=false;}
                }
                if(substep%rate==0 && substep/rate<12)
                    assert(std::fabs(position-(3+step*(substep/rate)))<0.00003f);
            }
            assert(!active && position==endpoint);
        }
    }
}

static void periodic_emission_owners() {
    using Operation=void(*)(VisualContext&);
    const std::array<Operation,5> counters={emission_counter_a,emission_counter_b,emission_counter_shared,
        emission_counter_collision,emission_counter_nonzero};
    const std::array<Operation,5> gates={emission_gate_a,emission_gate_b,emission_gate_shared,
        emission_gate_collision,emission_gate_nonzero};
    for(unsigned rate : {1u,2u,3u,4u}) {
        for(uint32_t anchor : {0u,7u,15u,111u,0xFFFFFFF0u}) {
            for(unsigned site=0;site<counters.size();++site) {
                std::array<std::vector<unsigned>,3> actual;
                unsigned unrelated_calls=0;
                core::logic_counter_source[1]=anchor;
                core::logic_counter_value[1]=anchor;
                core::logic_ordinal_value[1]=anchor;
                core::logic_counter_remainder[1]=0;
                for(unsigned step=1;step<=64*rate;++step) {
                    select_step(rate,step);
                    for(unsigned owner=0;owner<actual.size();++owner) {
                        VisualContext ctx{};ctx.raw_integer=uint32_t(anchor+step);
                        counters[site](ctx);
                        const auto nominal=site==4?ctx.r4.u32:site>=2?ctx.r9.u32:ctx.r7.u32;
                        ctx.trigger=site==4?nominal%5!=0:site==3?(nominal&31)==0:(nominal&15)==0;
                        ++unrelated_calls; // existing owner work remains outside gate
                        gates[site](ctx);
                        if(ctx.emitted)actual[owner].push_back(step/rate);
                    }
                }
                std::vector<unsigned> expected;
                for(unsigned frame=1;frame<=64;++frame) {
                    const uint32_t nominal=anchor+frame;
                    if(site==4?nominal%5!=0:site==3?(nominal&31)==0:(nominal&15)==0)
                        expected.push_back(frame);
                }
                for(const auto& events:actual)assert(events==expected);
                assert(unrelated_calls==64*rate*actual.size());
            }
        }
    }
}

int main() {
    integer_camera_and_hud();
    timeline_and_one_shot_latch();
    draw_counter_phase();
    scalar_tween_duration_and_endpoint();
    periodic_emission_owners();
    std::puts("visual/UI local adaptations passed including arbitrary-speed timeline and paused playback");
}
