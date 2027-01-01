"""Round-six contracts: lifecycle coverage lives in the direct C++ epoch tests."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from logic_rate_rewrites import DATA_PINS, SITES
from test_logic_rate_round4 import fixture, localize

# Independent instruction contracts; the old differential golden excludes only these additions.
ADDED = {
    'sub_8228E428': {
        0x8228E650: ('lfs f0,388(r29)', 'retention', 'f0'),
        0x8228E678: ('lvx128 v59,r31,r8', 'scale', 'v59'),
        0x8228E6B0: ('lvx128 v57,r31,r7', 'scale', 'v57'),
    },
    'sub_822B60F8': {0x822B6440: ('add r11,r10,r11', 'aligned', '')},
    'sub_823391C8': {
        0x82339224: ('lfs f12,2584(r11)', 'scale', 'f12'),
        0x8233924C: ('lfs f12,-4576(r11)', 'scale', 'f12'),
    },
    'sub_82339320': {
        0x82339378: ('lfs f0,-4576(r11)', 'scale', 'f0'),
        0x823394BC: ('addi r11,r11,1', 'aligned', ''),
        0x823394DC: ('addi r11,r11,-1', 'aligned', ''),
        0x823398FC: ('lfs f0,2584(r21)', 'scale', 'f0'),
    },
    'sub_82339AB0': {
        0x82339AF8: ('lfs f13,2584(r11)', 'scale', 'f13'),
        0x82339B20: ('lfs f13,-4576(r11)', 'scale', 'f13'),
        0x82339B44: ('lfs f13,2584(r11)', 'scale', 'f13'),
        0x82339B6C: ('lfs f13,-4576(r11)', 'scale', 'f13'),
    },
    'sub_8240E388': {
        0x8240E774: ('lwz r7,84(r1)', 'frame_integer', 'r7'),
        0x8240E890: ('lwz r10,84(r1)', 'frame_integer', 'r10'),
        0x8240F04C: ('lwz r11,84(r1)', 'frame_integer', 'r11'),
        0x8240EA30: ('lfs f13,0(r30)', 'scale', 'f13'),
        0x8240EA88: ('lfs f0,0(r30)', 'scale', 'f0'),
        0x8240EB18: ('lfs f0,0(r30)', 'scale', 'f0'),
        0x8240EBE4: ('lfs f0,0(r30)', 'scale', 'f0'),
        0x8240ECEC: ('lfs f0,0(r30)', 'scale', 'f0'),
        0x8240EE2C: ('lfs f0,17236(r10)', 'scale', 'f0'),
    },
    'sub_82498C48': {},
    'sub_82432598': {0x82432668: ('addi r11,r11,1', 'aligned', '')},
    'sub_82434238': {
        0x82434308: ('lfs f0,-24324(r11)', 'scale', 'f0'),
        0x82434358: ('addi r11,r11,1', 'aligned', ''),
    },
    'sub_82448F18': {0x82449024: ('lfs f0,0(r9)', 'lerp_alpha', 'f0')},
    # Round 7.
    'sub_822A9F58': {0x822AA298: ('beq cr6,0x822aa2d0', 'state0_displacement', '')},
    'sub_822EFCA0': {0x822EFD6C: ('addi r11,r11,255', 'aligned', '')},
    'sub_82328908': {0x82328B98: ('lfs f0,276(r30)', 'scale', 'f0')},
    'sub_8238DFB0': {0x8238E134: ('lfs f13,26980(r11)', 'lerp_alpha', 'f13')},
    'sub_8232E300': {0x8232E8D4: ('addi r11,r11,1', 'aligned', '')},
    # Round 8.
    'sub_82309490': {0x82309568: ('lfs f13,72(r9)', 'counter_float', 'f13')},
    'sub_8235CE60': {0x8235CF78: ('lfs f13,72(r11)', 'counter_float', 'f13')},
    'sub_8235C710': {0x8235C7B0: ('lfs f13,72(r11)', 'counter_float', 'f13')},
    'sub_8235D5E0': {0x8235D680: ('lfs f13,72(r11)', 'counter_float', 'f13')},
    'sub_8230A020': {0x8230A118: ('add r11,r11,r29', 'counter_term', 'r11,r29')},
    'sub_823311A8': {
        0x82331274: ('add r4,r11,r30', 'counter_term', 'r4,r30'),
        0x82331350: ('lfs f30,0(r29)', 'scale', 'f30'),
    },
    'sub_822F11B8': {0x822F13B8: ('lfs f0,8804(r10)', 'scale', 'f0')},
    'sub_82309DB0': {0x82309F60: ('lfs f13,-24324(r11)', 'scale', 'f13')},
    'sub_823F8358': {
        0x823F85CC: ('lwz r4,68(r5)', 'ordinal', 'r4,68'),
        0x823F85E8: ('li r9,1', 'decision_result', 'r9'),
        0x823F8654: ('stfs f11,48(r24)', 'aligned', ''),
        0x823F86B8: ('stfs f11,48(r24)', 'aligned', ''),
        0x823F889C: ('stfs f11,28(r24)', 'aligned', ''),
        0x823F88AC: ('stfs f13,24(r24)', 'aligned', ''),
        0x823F89D8: ('lwz r11,0(r24)', 'skip', '823F8AC4'),
    },
    'sub_823F9568': {
        0x823F974C: ('stw r3,0(r28)', 'aligned', ''),
        0x823F9764: ('stw r3,0(r27)', 'aligned', ''),
    },
    'sub_8234E820': {0x8234F3A4: ('fmuls f13,f0,f0', 'float_copy', 'f13,f0')},
    'sub_8234B160': {0x8234B1E4: ('lfs f12,1464(r21)', 'scale', 'f12')},
    'sub_8227BB98': {
        0x8227C058: ('fdivs f1,f31,f10', 'lerp_alpha', 'f1'),
        0x8227C290: ('fdivs f1,f31,f10', 'lerp_alpha', 'f1'),
        # Round 12: the position followers (interpolation service +132, (1-a)*previous + a*target) and the height gain.
        0x8227BEFC: ('fmuls f11,f13,f0', 'lerp_alpha', 'f11'),
        0x8227C4E0: ('fdivs f1,f31,f0', 'lerp_alpha', 'f1'),
        0x8227C514: ('fdivs f1,f31,f0', 'lerp_alpha', 'f1'),
        0x8227C6D0: ('fdivs f1,f31,f0', 'lerp_alpha', 'f1'),
        0x8227C7B0: ('fdivs f1,f31,f0', 'lerp_alpha', 'f1'),
        0x8227C88C: ('fdivs f1,f31,f0', 'lerp_alpha', 'f1'),
        0x8227CB00: ('fdivs f1,f31,f13', 'lerp_alpha', 'f1'),
        # Round 14: the steering yaw offset (f1, time based in sub_8227CEF0) is added to the eye yaw +100 on every call,
        # and +100 seeds the next yaw smoothing: at x3 a nominal frame added three offsets. One step adds offset/N.
        0x8227C340: ('lis r11,-31771', 'scale', 'f1'),
    },
    'sub_823F2EC8': {pc: (asm, 'playback_aligned', '') for pc, asm in (
        (0x823F3398, 'stfs f13,1116(r31)'), (0x823F33E8, 'stw r10,1124(r31)'), (0x823F33EC, 'stw r9,1128(r31)'),
        (0x823F3480, 'stfs f12,1132(r31)'), (0x823F2F80, 'stfs f11,1104(r31)'), (0x823F2F94, 'stfs f7,1008(r31)'),
        (0x823F2FA8, 'stfs f3,1012(r31)'), (0x823F2FBC, 'stfs f13,1016(r31)'), (0x823F2FD0, 'stfs f9,1024(r31)'),
        (0x823F2FE4, 'stfs f5,1028(r31)'), (0x823F2FF8, 'stfs f1,1032(r31)'), (0x823F300C, 'stfs f11,1040(r31)'),
        (0x823F3020, 'stfs f7,1044(r31)'), (0x823F3034, 'stfs f3,1048(r31)'))},
    # Round 9.
    'sub_8235AA48': {
        0x8235AB44: ('lfs f13,360(r31)', 'scale', 'f13'),
        0x8235ACD0: ('lfs f12,2668(r10)', 'scale', 'f12'),
        0x8235AD04: ('lfs f0,712(r10)', 'scale', 'f0'),
        0x8235AD2C: ('lfs f0,1972(r10)', 'scale', 'f0'),
    },
    'sub_8235B0B0': {0x8235B1F0: ('lfs f6,556(r31)', 'scale', 'f6')},
    'sub_8235B208': {0x8235B21C: ('lfs f13,556(r3)', 'scale', 'f13')},
    # Round 11 (runtime trace): bar release step, Final Factory lift, body procedural nodes.
    'sub_82321BD8': {0x82322154: ('lfs f8,40(r4)', 'nominal_frame', 'f8')},
    'sub_822EB1F0': {
        0x822EB3B4: ('lfs f13,84(r31)', 'scale', 'f13'),
        0x822EB490: ('lfs f13,84(r31)', 'scale', 'f13'),
        0x822EB52C: ('lfs f13,84(r31)', 'scale', 'f13'),
    },

    'sub_822957B0': {0x8229581C: ('lfs f0,-19296(r10)', 'scale', 'f0')},
    'sub_82294C88': {0x82294CF4: ('lfs f0,-19296(r10)', 'scale', 'f0')},
    'sub_822967E0': {0x8229684C: ('lfs f0,-19296(r10)', 'scale', 'f0')},
    'sub_82293B50': {0x82293BC4: ('lfs f0,-19296(r10)', 'scale', 'f0')},
    'sub_82296D40': {0x82296DC0: ('lfs f0,-15064(r25)', 'scale', 'f0')},
    'sub_82293568': {0x822935E8: ('lfs f0,-19296(r11)', 'scale', 'f0')},
    'sub_82295D08': {0x82295D74: ('lfs f0,-19296(r10)', 'scale', 'f0')},
    'sub_82297768': {0x822977FC: ('lfs f11,30444(r29)', 'scale', 'f11')},
    'sub_82292F48': {0x82292FB8: ('lfs f12,0(r30)', 'scale', 'f12')},
    'sub_822926C8': {0x82292734: ('lfs f0,-19296(r10)', 'scale', 'f0')},
    'sub_822951E0': {0x82295254: ('lfs f0,-788(r8)', 'scale', 'f0')},
    'sub_82292140': {0x822921AC: ('lfs f0,-19296(r10)', 'scale', 'f0')},
    # Round 12: type-12 attached camera, the same position followers.
    'sub_82274DB0': {
        0x822751B4: ('fdivs f1,f31,f0', 'lerp_alpha', 'f1'),
        0x822751D8: ('fdivs f1,f31,f13', 'lerp_alpha', 'f1'),
        0x82275200: ('fdivs f1,f31,f12', 'lerp_alpha', 'f1'),
    },
    # Round 12: effect backend (task update once per step): the instance timeline (+80) and wait counter (+92) step
    # by one per call, and the particle worker's life, spawn, motion and colour are in per-call units. They now step
    # on aligned steps only, so every effect plays at the nominal rate (in 60 Hz steps above x1).
    'sub_824C9450': {
        0x824C94DC: ('addi r8,r10,1', 'increment', 'r8,r10'),
        0x824C960C: ('addi r10,r10,1', 'aligned', ''),
    },
    'sub_824CFD60': {0x824CFDE4: ('lwz r9,0(r31)', 'skip', '824CFE40')},
    # Round 12: ring can rings (vtable 0x821A3274) and scattered rings (0x821A317C): the collision callback runs a whole
    # per-frame velocity update (launch, drag, gravity, bounce, 240-call life) every step and the integrator adds the
    # velocity per call. The callback runs on aligned steps only; each step adds velocity/N.
    'sub_8232A848': {0x8232A858: ('lwz r11,500(r5)', 'skip', '8232AB80')},
    'sub_8232B620': {
        0x8232B718: ('lfs f13,64(r11)', 'scale', 'f13'),
        0x8232B724: ('lfs f11,68(r11)', 'scale', 'f11'),
        0x8232B734: ('lfs f8,72(r11)', 'scale', 'f8'),
    },
    'sub_82325E48': {0x82325E58: ('lwz r11,372(r5)', 'skip', '82326124')},
    'sub_82326D60': {
        0x82326F1C: ('lfs f13,64(r11)', 'scale', 'f13'),
        0x82326F2C: ('lfs f10,68(r11)', 'scale', 'f10'),
        0x82326F38: ('lfs f8,72(r11)', 'scale', 'f8'),
    },
    # Round 12: dolphin tow. The towed jump adds the velocity vector +96 to the position per step, and the lateral
    # control (side speed +256, drift +260, centring spring, +248 integration) is in per-call units.
    'sub_82349F78': {0x8234A128: ('lvx128 v59,r31,r9', 'scale', 'v59')},
    'sub_82349920': {
        0x82349B10: ('lfs f0,6864(r11)', 'scale', 'f0'),
        0x82349B40: ('lfs f13,6864(r10)', 'scale', 'f13'),
        0x82349B70: ('lfs f13,6868(r11)', 'scale', 'f13'),
        0x82349B9C: ('lfs f13,6868(r11)', 'scale', 'f13'),
        0x82349CB4: ('lfs f12,-12560(r11)', 'scale', 'f12'),
        0x82349CCC: ('lfs f12,-12556(r11)', 'scale', 'f12'),
        0x82349D1C: ('lfs f12,-12560(r11)', 'scale', 'f12'),
        0x82349D34: ('lfs f12,-12556(r11)', 'scale', 'f12'),
        0x82349DE0: ('lfs f12,-12548(r11)', 'scale', 'f12'),
        0x82349E24: ('lfs f0,-12548(r11)', 'scale', 'f0'),
        0x82349E68: ('lfs f13,-12556(r11)', 'scale', 'f13'),
        0x82349E94: ('lfs f13,-12556(r11)', 'scale', 'f13'),
        0x82349ED0: ('fadds f13,f11,f10', 'scale', 'f13'),
    },
    'sub_823C1A68': {
        # Round 13: Bowling Strike ball (item action 3, vt 0x821A4F70) rolls with a per-call integrator: velocity +448
        # stays in per-frame units; the gravity and slope increments and the position step become per step.
        0x823C1E64: ('lfs f0,160(r1)', 'scale', 'f30'),     # Ground slope acceleration (after the fabs join).
        0x823C1FE4: ('fmuls f30,f24,f0', 'scale', 'f30'),   # Airborne gravity into +448 and +416.
        0x823C1FEC: ('fmuls f29,f29,f0', 'scale', 'f29'),
        0x823C1FF0: ('fmuls f28,f28,f0', 'scale', 'f28'),
        0x823C20F0: ('lfs f13,0(r30)', 'scale', 'f13'),     # Sweep target: position + +448/rate.
        0x823C20F8: ('lfs f12,4(r30)', 'scale', 'f12'),
        0x823C2100: ('lfs f10,8(r30)', 'scale', 'f10'),
    },
    # Round 13: Target Torpedo (item action 1, vt 0x821A500C). The collision callback recomputes the per-frame
    # velocity (+192 -> body+64), the homing blend, the 60-call lockout +676 and the dt speed ramp every step, and the
    # flight state adds body+64 to the position per step. The flight life and its thresholds are dt-scaled (600*dt,
    # 540*dt), i.e. counted in steps. The callback runs once per nominal frame, body+64 moves 1/rate per step, and the
    # life and thresholds get their nominal 600/540/590/599 frames.
    'sub_823C6ED0': {
        0x823C6EF0: ('cmplwi cr6,r11,6', 'skip', '823C6FD4'),     # Unaligned: re-emit the held +192.
        0x823C6F34: ('lfs f0,40(r7)', 'nominal_frame', 'f0'),      # 540*dt threshold and +236 += +240*dt.
        0x823C6F80: ('lfs f12,40(r10)', 'nominal_frame', 'f12'),   # +648 -= dt.
    },
    'sub_823C9908': {
        0x823C9BE4: ('lfs f13,40(r11)', 'nominal_frame', 'f13'),   # 600*dt-10 flight-sound threshold.
        0x823C9C3C: ('lfs f13,64(r11)', 'scale', 'f13'),            # pos += body+64 (per nominal frame).
        0x823C9C48: ('lfs f11,68(r11)', 'scale', 'f11'),
        0x823C9C5C: ('lfs f7,72(r11)', 'scale', 'f7'),
        0x823C9E4C: ('lfs f11,40(r9)', 'nominal_frame', 'f11'),    # 600*dt-1 target-marker threshold.
    },
    'sub_823C7538': {0x823C775C: ('lfs f6,40(r3)', 'nominal_frame', 'f6')},    # Flight life +652 = 600 frames.
    'sub_823C7CC8': {0x823C7D0C: ('lfs f11,40(r8)', 'nominal_frame', 'f11')},  # 540*dt homing start (callback path).
    'sub_823C7B08': {0x823C7B40: ('lfs f11,40(r9)', 'nominal_frame', 'f11')},  # int(540*dt) (callback path).
    # Round 13: Bowling Strike ball growth and low-speed push, per call.
    'sub_823C1370': {
        0x823C13B4: ('fmuls f0,f13,f0', 'scale', 'f0'),     # Ball growth +244 += 2*(+484) per call.
        0x823C1584: ('fmuls f0,f29,f1', 'scale', 'f0'),     # Low-speed push along v.
        0x823C158C: ('fmuls f12,f28,f1', 'scale', 'f12'),
        0x823C1590: ('fmuls f11,f27,f1', 'scale', 'f11'),
    },
    # Round 13: Soda Rocket (item 2): rider speed +1916 += 0.00926 per call up to its cap; end fade 0.08 per call.
    'sub_823D0B30': {
        0x823D0BF0: ('lfs f11,-4576(r11)', 'scale', 'f11'),
        0x823D112C: ('lfs f0,-10000(r11)', 'scale', 'f0'),
    },
    # Round 13: the shared held-item fade (every item action, once per step): +208 += +216 per call.
    'sub_823BE350': {0x823BE390: ('lfs f12,8(r11)', 'scale', 'f12')},
    # Round 13: end-of-use fades +248 -= const per call (item 4, Ring Can action).
    'sub_823CC470': {0x823CC7C8: ('lfs f0,56(r10)', 'scale', 'f0')},
    'sub_823CFBF8': {0x823CFE0C: ('lfs f0,0(r28)', 'scale', 'f0')},
    # Round 13: cosmetic tweens: torpedo +368 vector tween, soda can position tween, Octo 50-call size ramp.
    'sub_823D2920': {
        0x823D295C: ('lvx128 v63,r0,r3', 'scale', 'v63'),
        0x823D29D4: ('lvx128 v60,r0,r3', 'scale', 'v60'),
    },
    'sub_823D26B8': {0x823D276C: ('lvx128 v59,r3,r9', 'scale', 'v59')},
    'sub_823C5028': {0x823C50E4: ('stw r11,292(r3)', 'aligned', '')},
    # Round 14: post-hit part tumble of knockable map objects (scratchpad r14_knockables.md): the part routine
    # adds fixed angle/position steps (and rand() for 823366C0/82347A00) once per step while the object is broken;
    # it now runs on aligned steps. The shared knock-away flight 822DF430 is already nominal (round 4).
    'sub_82347F80': {
        0x82348120: ('bl 0x82347a00', 'aligned', ''),
    },
    'sub_82336C80': {
        0x82336E14: ('bl 0x823366c0', 'aligned', ''),
    },
    'sub_82369160': {
        0x82369304: ('bl 0x82368b48', 'aligned', ''),
    },
    'sub_8236A258': {
        0x8236A3F8: ('bl 0x8236a508', 'aligned', ''),
    },
    'sub_8236D4E8': {
        0x8236D594: ('bl 0x8236cf60', 'aligned', ''),
    },
    'sub_823760F0': {
        0x8237628C: ('bl 0x823759f8', 'aligned', ''),
    },
    'sub_82377AB8': {
        0x82377C6C: ('bl 0x82377198', 'aligned', ''),
    },
    'sub_82389FE0': {
        0x8238A170: ('bl 0x82389690', 'aligned', ''),
    },
    'sub_82392D50': {
        0x82392EB0: ('bl 0x82392218', 'aligned', ''),
    },
    'sub_822E1340': {
        0x822E146C: ('bl 0x822e1150', 'aligned', ''),
    },
    'sub_822EE568': {
        0x822EE85C: ('bl 0x822ee360', 'aligned', ''),
        0x822EE7A8: ('lwz r9,68(r10)', 'ordinal', 'r9,68'),
        0x822EE7B4: ('beq cr6,0x822ee82c', 'skip', '822EE82C'),
        0x822EE820: ('lfs f10,40(r10)', 'nominal_frame', 'f10'),
    },
    # Round 13: course gimmicks.
    'sub_823906D0': {
        0x82390734: ('lfs f12,448(r31)', 'scale', 'f12'),
        0x8239084C: ('lfs f12,444(r31)', 'scale', 'f12'),
    },
    'sub_8237BEF8': {
        0x8237C2C8: ('addi r9,r10,1', 'increment', 'r9,r10'),
        0x8237C2D0: ('lfsx f0,r28,r31', 'scale', 'f0'),
    },
    'sub_8237D308': {
        0x8237D49C: ('addi r8,r8,1', 'aligned', ''),
    },
    'sub_8237D4D0': {
        0x8237D600: ('addi r11,r11,-1', 'aligned', ''),
    },
    'sub_8237F508': {
        0x8237F6D4: ('addi r11,r11,1', 'aligned', ''),
    },
    'sub_823AB3B8': {
        0x823AB414: ('lis r11,-31771', 'skip', '823AB7D8'),
    },
    'sub_8231CA00': {
        0x8231CACC: ('fdivs f4,f5,f7', 'scale', 'f4'),
        0x8231CB5C: ('fmuls f6,f7,f13', 'scale', 'f6'),
        0x8231D160: ('lfs f11,244(r31)', 'skip', '8231D1A8'),
    },
    'sub_82371648': {
        0x82371738: ('lfs f3,0(r29)', 'lerp_alpha', 'f3'),
    },
    'sub_82373060': {
        0x823730B8: ('lfs f3,-11976(r30)', 'lerp_alpha', 'f3'),
    },
    'sub_82371DA0': {
        0x82371EBC: ('fdivs f9,f12,f10', 'scale', 'f9'),
        0x82371EE8: ('fdivs f9,f13,f12', 'scale', 'f9'),
    },
    'sub_823712B8': {
        0x82371344: ('lfs f1,96(r5)', 'lerp_alpha', 'f1'),
    },
    'sub_823720C8': {
        0x8237216C: ('lfs f1,17236(r9)', 'lerp_alpha', 'f1'),
        0x823721C4: ('fmuls f12,f13,f0', 'scale', 'f12'),
    },
    'sub_823734B0': {
        0x82373514: ('lfs f0,-24324(r10)', 'scale', 'f0'),
        0x823735C4: ('lfs f0,-4492(r10)', 'scale', 'f0'),
        0x8237363C: ('lfs f0,480(r9)', 'scale', 'f0'),
    },
    'sub_823515E8': {
        0x823516B8: ('lfs f0,1972(r25)', 'scale', 'f0'),
        0x823516C4: ('lfs f0,-928(r11)', 'scale', 'f0'),
    },
    'sub_82350E98': {
        0x82351278: ('lfs f0,712(r25)', 'scale', 'f0'),
        0x82350F6C: ('addi r7,r11,1', 'increment', 'r7,r11'),
        0x82350F8C: ('mr r4,r23', 'skip', '8235113C'),
    },
    'sub_82353288': {
        0x823532B8: ('addi r7,r10,1', 'increment', 'r7,r10'),
        0x823532E0: ('lis r9,-32231', 'skip', '82353544'),
    },
    'sub_82351C30': {
        0x82351E60: ('lfs f13,1004(r30)', 'scale', 'f13'),
    },
    'sub_823520F8': {
        0x82352120: ('addi r11,r11,1', 'aligned', ''),
        0x8235214C: ('lwz r11,232(r3)', 'skip', '823521E4'),
    },
    'sub_8239F518': {
        0x8239F650: ('lfs f14,2996(r6)', 'scale', 'f14'),
        0x8239F658: ('lfs f28,2532(r6)', 'scale', 'f28'),
    },
    'sub_8239E8B0': {
        0x8239EA78: ('lvx128 v62,r31,r10', 'scale', 'v62'),
        0x8239EAB8: ('lvx128 v59,r31,r10', 'scale', 'v59'),
        0x8239EAF0: ('lfs f0,-10912(r11)', 'scale', 'f0'),
    },
    'sub_823A60C0': {
        0x823A6DC0: ('lfsx f0,r27,r31', 'skip', '823A6DD8'),
    },
    'sub_823A24B0': {
        0x823A2C20: ('lfs f13,15324(r11)', 'scale', 'f13'),
    },
    'sub_82302960': {
        0x82302EA8: ('lfs f13,440(r11)', 'skip', '82302ED0'),
    },
    'sub_82304128': {
        0x82304878: ('lfs f13,436(r11)', 'skip', '823048A0'),
    },
    'sub_822DD720': {
        0x822DD820: ('lis r11,-32230', 'skip', '822DD8CC'),
    },
    'sub_82318760': {
        0x82318804: ('addi r11,r11,1', 'aligned', ''),
    },
    'sub_82319160': {
        0x82319310: ('lwz r11,5792(r26)', 'skip', '823193A8'),
        0x823193BC: ('lwz r11,5792(r26)', 'skip', '82319454'),
    },
    'sub_823AA728': {
        0x823AAB14: ('addi r11,r11,255', 'aligned', ''),
    },
    'sub_823AF578': {
        0x823AF5D0: ('addic. r11,r11,-1', 'addic_tick', 'r11'),
        0x823AF5FC: ('addi r11,r11,255', 'aligned', ''),
    },
    'sub_823AF930': {
        0x823AFADC: ('addi r30,r11,20', 'skip', '823AFBF0'),
    },
    'sub_82368528': {
        0x823685E8: ('lfs f12,576(r3)', 'scale', 'f12'),
        0x82368628: ('lfs f12,580(r3)', 'scale', 'f12'),
    },
    'sub_823434A8': {
        0x823439B8: ('lfs f0,244(r11)', 'skip', '82343AF8'),
    },
    'sub_82342900': {
        0x82342964: ('lfs f0,30644(r11)', 'scale', 'f0'),
    },
    'sub_823B0B90': {
        0x823B11A8: ('addi r11,r11,1', 'aligned', ''),
        0x823B1244: ('addic. r11,r9,-1', 'increment', 'r11,r9'),
        0x823B124C: ('bne 0x823b12f4', 'skip', '823B12F4'),
    },
    'sub_822EFE78': {
        0x822EFFC8: ('lfs f31,17236(r11)', 'scale', 'f31'),
    },
    'sub_822E21C8': {
        0x822E2398: ('lfs f0,17236(r11)', 'scale', 'f0'),
    },
    'sub_82335BC0': {
        0x82335BFC: ('lis r11,-32231', 'skip', '82335D2C'),
    },
    'sub_8235FB20': {
        0x8235FB7C: ('lfs f13,8(r4)', 'scale', 'f13'),
        0x8235FB8C: ('lfs f11,-24324(r5)', 'scale', 'f11'),
    },
    'sub_82361030': {
        0x823610C4: ('lfs f13,8(r4)', 'scale', 'f13'),
        0x823610D4: ('lfs f11,-24324(r5)', 'scale', 'f11'),
    },
    'sub_82374328': {
        0x82374364: ('lis r8,-32232', 'skip', '82374828'),
    },
    'sub_82376480': {
        0x82376800: ('lis r10,21845', 'skip', '82376854'),
    },
    'sub_823809F0': {
        0x82380B70: ('lis r10,21845', 'skip', '82380BC8'),
    },
    'sub_82386B98': {
        0x82386C04: ('lhz r11,672(r31)', 'skip', '82386E80'),
    },
    'sub_823801E0': {
        0x82380220: ('lis r10,-32252', 'skip', '823802D4'),
    },
    'sub_823876A8': {
        0x823876F4: ('lis r8,-32232', 'skip', '823878F0'),
    },
    'sub_8238B510': {
        0x8238B560: ('lis r10,-32231', 'skip', '8238B6E8'),
    },
    'sub_823A80C0': {
        0x823A8264: ('bl 0x823a78a8', 'aligned', ''),
    },
    'sub_823A4188': {
        0x823A4318: ('bl 0x823a39d8', 'aligned', ''),
    },
    'sub_82396508': {
        0x823966A8: ('bl 0x82396050', 'aligned', ''),
    },
    'sub_823978F8': {
        0x82397AAC: ('bl 0x82397340', 'aligned', ''),
    },
    'sub_8239E0B8': {
        0x8239E32C: ('bl 0x8239e428', 'aligned', ''),
    },
    'sub_823AE370': {
        0x823AE504: ('bl 0x823adec8', 'aligned', ''),
    },
    'sub_823915E8': {
        0x82391714: ('fadds f12,f13,f0', 'frame_timer', 'f12,f0,1'),
    },
    'sub_8239A8A8': {
        0x8239AB40: ('fadds f11,f12,f13', 'frame_timer', 'f11,f13,1'),
    },
    'sub_82395288': {
        0x8239544C: ('fmadds f11,f12,f0,f13', 'frame_timer', 'f11,f13,2'),
    },
    'sub_8232EC78': {
        0x8232ED70: ('addic. r11,r11,-1', 'addic_tick', 'r11'),
    },
}
# Earlier-round functions that gained a site in a later round (their pins and older sites stay in the goldens).
EXTENDED = {'sub_8228E428', 'sub_82321BD8', 'sub_823C1A68', 'sub_82350E98', 'sub_823515E8', 'sub_82353288'}
# Sites a later round changed, with the spec the goldens recorded.
REPLACED = {'sub_8231F5F8': {0x8231F82C: ('frsp f5,f6', 'float_copy', 'f5,f10')}}
NEW_BODIES = set(ADDED) - EXTENDED
NEW_DATA = {0x821A9C78, 0x821A9C90, 0x821A9CF8, 0x82196BB4,
            0x82197448, 0x8218EE20, 0x8218D9BC, 0x82183D50}


def emit_cpp(path):
    code = r'''
#include "logic_rate_guest.h"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
union PPCRegister {uint64_t u64; uint32_t u32; int64_t s64; int32_t s32; double f64;};
struct PPCVRegister {float f32[4]{};};
struct Context {
'''
    code += 'PPCRegister ' + ','.join(f'{kind}{i}{{}}' for kind in ('r', 'f') for i in range(32)) + ';\n'
    code += r'''
    PPCVRegister v57{},v59{},v60{},v62{},v63{},input{},position{};
    uint32_t count=100,increment=1;
    float value=1,coefficient=.125f,delta=1;
};
#define PPC_FUNC_PROLOGUE()
#define PPC_FUNC(name) void name(Context& ctx,uint8_t* base)
'''
    entries = []
    for sites in ADDED.values():
        for pc, (asm, op, reg) in sites.items():
            if op not in ('aligned', 'frame_integer', 'scale', 'lerp_alpha', 'retention'):
                continue  # Other operations need guest state this Context lacks: x34 and the text tests cover them.
            prefix = ''
            if op == 'aligned':
                prefix = '\tctx.r11.u64=ctx.count; ctx.r10.u64=ctx.increment;\n'
                direction = -1 if asm.endswith(',-1') else 1
                original = '\tctx.r11.u64 ' + ('-=1;' if direction < 0 else '+=ctx.r10.u64;') + '\n'
                after = '\tctx.count=ctx.r11.u32;\n'
            elif op == 'frame_integer':
                original = f'\tctx.{reg}.u64=uint32_t(ctx.delta);\n'
                after = f'\tctx.count+=ctx.{reg}.u32;\n'
            elif reg.startswith('v'):
                original = f'\tctx.{reg}=ctx.input;\n'
                after = ''.join(f'\tctx.position.f32[{i}]+=ctx.{reg}.f32[{i}];\n' for i in range(4))
            else:
                original = f'\tctx.{reg}.f64=ctx.coefficient;\n'
                if op == 'lerp_alpha':
                    after = f'\tctx.value=float(ctx.value+(2.0-ctx.value)*ctx.{reg}.f64);\n'
                else:
                    after = f'\tctx.value=float(ctx.value {"*" if op == "retention" else "+"} ctx.{reg}.f64);\n'
            old, changed = fixture(op, reg, original, after)
            names = []
            for label, body, localized in [('old', old, False), ('now', changed, False), ('local', changed, True)]:
                # Use valid generated function names so the actual localization pass handles them.
                name = f'sub_{pc + {"old": 0, "now": 0x10000000, "local": 0x20000000}[label]:08X}'
                body = body.replace('\tPPC_FUNC_PROLOGUE();\n', '\tPPC_FUNC_PROLOGUE();\n' + prefix)
                text = f'PPC_FUNC({name}) {{\n' + body + '}\n'
                code += localize(text) if localized else text
                names.append(name)
            entries.append('{' + ','.join(names) + '}')
    code += 'using Hook=void(*)(Context&,uint8_t*);\nstruct Pair{Hook old,now,local;};\nconst Pair pairs[]={' + ','.join(entries) + '};\n'
    code += r'''
bool equal(const Context& a,const Context& b){
    if(a.count!=b.count || std::bit_cast<uint32_t>(a.value)!=std::bit_cast<uint32_t>(b.value))return false;
    for(unsigned i=0;i<4;++i)if(std::bit_cast<uint32_t>(a.position.f32[i])!=std::bit_cast<uint32_t>(b.position.f32[i]))return false;
    return true;
}
void setup(unsigned rate,unsigned step){core::active_logic_rate=rate;core::active_logic_aligned=step%rate==0;}
int main(){
    for(const auto& p:pairs)for(unsigned variant=0;variant<128;++variant){
        Context seed;seed.count=variant;seed.increment=variant%2;seed.value=float(int(variant)-64)*.125f;
        seed.coefficient=float(variant)/128;seed.input={{-.125f,.25f,1.0f,-2.0f}};
        setup(1,1);auto reference=seed;p.old(reference,nullptr);
        for(Hook h:{p.now,p.local}){auto actual=seed;h(actual,nullptr);assert(equal(reference,actual));}
        for(unsigned rate:{2u,3u,4u})for(unsigned phase=1;phase<=rate;++phase){
            setup(rate,phase);auto a=seed,b=seed;a.delta=b.delta=1.0f/rate;
            p.now(a,nullptr);p.local(b,nullptr);assert(equal(a,b));
        }
    }
    for(const auto& p:pairs)for(unsigned rate:{1u,2u,3u,4u}){
        Context reference,actual;reference.coefficient=actual.coefficient=.99f;
        reference.input=actual.input={{.25f,-.5f,.125f,0}};actual.delta=1.0f/rate;
        for(unsigned frame=1;frame<=50;++frame){
            setup(1,1);p.old(reference,nullptr);
            for(unsigned sub=1;sub<=rate;++sub){setup(rate,sub);p.local(actual,nullptr);}
            assert(reference.count==actual.count);
            assert(std::abs(reference.value-actual.value)<.0002f);
            for(unsigned i=0;i<4;++i)assert(std::abs(reference.position.f32[i]-actual.position.f32[i])<.0002f);
        }
    }
    // Charge: exactly 50 nominal frames, including the saturated/disabled addend.
    for(unsigned rate:{1u,2u,3u,4u}){
        Context c;c.count=0;
        for(unsigned step=1;step<=70*rate;++step){setup(rate,step);c.increment=c.count<50;sub_A22B6440(c,nullptr);
            assert(c.count==std::min(step/rate,50u));}
        // Both overlay elapsed paths and the countdown receive 480 nonzero quanta, never int(1/rate)==0 forever.
        for(Hook h:{sub_A240E774,sub_A240E890,sub_A240F04C}){
            Context timer;timer.count=0;timer.delta=1.0f/rate;
            for(unsigned step=1;step<=480*rate;++step){setup(rate,step);h(timer,nullptr);assert(timer.count==step/rate);}
        }
        // A recurring stroke retains its nominal interval within one cadence quantum at every phase.
        for(unsigned phase=1;phase<=rate;++phase){
            Context interval;interval.count=1;
            for(unsigned step=phase+1;step<phase+30*rate;++step){setup(rate,step);sub_A23394BC(interval,nullptr);}
            assert(interval.count==30+unsigned(phase<rate));
            assert(10.0f/float(interval.count-1)>=10.0f/30 && 10.0f/float(interval.count-1)<=10.0f/29);
            Context boost;boost.count=15;
            for(unsigned step=1;step<=15*rate;++step){setup(rate,step);sub_A23394DC(boost,nullptr);assert(boost.count==15-step/rate);}
        }
    }
    std::puts("Round 6: every new site x1 parity, x1..x4 localization, charge, swim interval/window, overlay expiry and oscillator recurrences passed.");
}
'''
    Path(path).write_text(code.replace('#include <array>', '#include <array>\n#include <bit>\n#include <algorithm>'))


class Round6Test(unittest.TestCase):
    def test_state0_displacement_text(self):
        import hashlib
        from unittest.mock import patch
        import logic_rate_rewrites as rewrites
        name = 'sub_10000000'
        body = '\tPPC_FUNC_PROLOGUE();\n\t// beq cr6,0x10000008\n\tif (ctx.cr6.eq) goto loc_10000008;\nloc_10000008:\n\treturn;\n'
        with patch.dict(rewrites.PINS, {name: hashlib.sha256(b'beq cr6,0x10000008\n').hexdigest()}), \
                patch.dict(rewrites.SITES, {name: {0x10000000: ('beq cr6,0x10000008', 'state0_displacement', '')}}):
            text = rewrites.rewrite_logic_rate(body, name)
        # x1 keeps the original branch only; above x1 state 0 divides the three stack components first.
        self.assertIn('if (logic_rate_state.rate > 1 && ctx.cr6.eq) {', text)
        for offset in (96, 100, 104):
            self.assertIn(f'temp.u32 = PPC_LOAD_U32(ctx.r1.u32 + {offset});', text)
            self.assertIn(f'PPC_STORE_U32(ctx.r1.u32 + {offset}, temp.u32);', text)
        self.assertEqual(text.count('/ logic_rate_state.rate'), 3)
        self.assertLess(text.index('PPC_STORE_U32(ctx.r1.u32 + 104'), text.index('if (ctx.cr6.eq) goto loc_10000008;'))

    def test_counter_term_and_float_text(self):
        import hashlib
        from unittest.mock import patch
        import logic_rate_rewrites as rewrites
        name = 'sub_10000000'
        for op, operand, asm, cpp in (('counter_term', 'r11,r29', 'add r11,r11,r29', 'ctx.r11.u64 = ctx.r11.u64 + ctx.r29.u64;'),
                                      ('counter_float', 'f13', 'lfs f13,72(r9)', 'ctx.f13.f64 = 1.0;')):
            body = f'\tPPC_FUNC_PROLOGUE();\n\t// {asm}\n\t{cpp}\n\treturn;\n'
            with patch.dict(rewrites.PINS, {name: hashlib.sha256((asm + '\n').encode()).hexdigest()}), \
                    patch.dict(rewrites.SITES, {name: {0x10000000: (asm, op, operand)}}):
                text = rewrites.rewrite_logic_rate(body, name)
            # The snapshot carries counter 68 (mask bit 2) and the original instruction runs first at every rate.
            self.assertIn('core::logic_rate_snapshot<0x04>()', text)
            self.assertLess(text.index(cpp), text.index('if (logic_rate_state.rate > 1) {'))
            self.assertIn('logic_rate_state.counter(68, ', text)
            self.assertIn('logic_rate_state.source[1]', text)

    def test_all_new_instruction_contracts(self):
        for name, sites in ADDED.items():
            for pc, expected in sites.items():
                self.assertEqual(SITES[name][pc], expected)
        for name in NEW_BODIES:
            self.assertEqual(SITES[name], ADDED[name])

    def test_vector_scale_preserves_original_x1_load(self):
        old, changed = fixture('scale', 'v59', '\tctx.v59=ctx.input;\n')
        self.assertIn('ctx.v59=ctx.input;', old)
        self.assertIn('if (logic_rate_state.rate > 1)', changed)
        for i in range(4):
            self.assertIn(f'ctx.v59.f32[{i}] /= logic_rate_state.rate;', changed)

    def test_timeline_has_only_its_parent_playback_gate(self):
        self.assertEqual(SITES['sub_824AE728'], {})
        self.assertEqual(SITES['sub_824AE3E8'][0x824AE3E8], ('mflr r12', 'playback_tick', ''))

    def test_state_occupancy_is_not_playback_cadence(self):
        self.assertEqual(SITES['sub_822C03D0'], {
            0x822C093C: ('addi r11,r11,1', 'aligned', ''),
            0x822C0940: ('addi r10,r10,-1', 'aligned', ''),
        })

    def test_both_boarding_tables_pin_the_complete_scalar_chain(self):
        for table in (0x821AA770, 0x821A9C74):
            for offset, callback in ((4, 0x829337A8), (28, 0x8249A7E8), (132, 0x824B2850)):
                self.assertEqual(DATA_PINS[table + offset], callback)


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--emit-cpp':
        emit_cpp(sys.argv[2])
    else:
        unittest.main()
