"""Pinned, instruction-local race-rate adaptations; run before register localization."""
import hashlib
from pathlib import Path
import re
import struct
import tomllib

ROOT = Path(__file__).resolve().parents[1]
PINS = tomllib.loads((ROOT / 'config/recomp.toml').read_text())['logic_rate_hooks']
INSTRUCTION = re.compile(r'^\t// ([a-z][a-z0-9.+-]*(?: [^\n]*)?)$', re.M)

# Original instruction comments stay intact for localization and address recovery.
SITES = {
    'sub_822AB3B0': {
        0x822AC9EC: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1'),
        0x822AB4B0: ('addi r11,r11,-1', 'aligned', ''),
        0x822AB840: ('lfs f13,256(r31)', 'scale', 'f13'),
        0x822AB844: ('lfs f12,260(r31)', 'scale', 'f12'),
        0x822AB850: ('lfs f9,264(r31)', 'scale', 'f9'),
        0x822AC9C8: ('addi r6,r11,1', 'increment', 'r6,r11'),
        0x822ACA40: ('blt cr6,0x822acb00', 'skip', '822ACB00'),
    },
    'sub_8238E7B8': {
        0x8238E8D4: ('fadds f12,f13,f0', 'frame_timer', 'f12,f0,1'),
        0x8238EAB0: ('addi r11,r11,-1', 'aligned', ''),
        0x8238EBD8: ('addi r11,r11,-1', 'aligned', ''),
        0x8238EC24: ('lfd f13,3144(r10)', 'scale', 'f13'),
        0x8238EC34: ('lfs f0,11276(r11)', 'scale', 'f0'),
        0x8238EC54: ('lfs f0,6428(r11)', 'scale', 'f0'),
        0x8238ECA4: ('fmuls f4,f11,f13', 'scale', 'f4'),
        0x8238ECE0: ('fmuls f8,f9,f13', 'scale', 'f8'),
    },
    'sub_82370588': {
        0x82370644: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1'),
        0x82370678: ('fdivs f1,f31,f0', 'boarding_alpha', ''),
        0x8237070C: ('lwz r10,132(r11)', 'boarding_callback', ''),
        0x82370754: ('lfs f0,2576(r7)', 'scale', 'f0'),
    },
    'sub_824B24A8': {},
    'sub_82498C48': {},  # Installs the base interpolation table after constructing the service.
    'sub_824B2850': {},
    'sub_8249A7E8': {},
    'sub_829337A8': {},
    'sub_822ACF10': {
        0x822ACF94: ('lwz r5,56(r6)', 'ordinal', 'r5,56'),
        0x822ACFB4: ('bne cr6,0x822ad5e4', 'skip', '822AD5E4'),
    },
    'sub_82232600': {
        0x82232624: ('lwz r11,76(r8)', 'ordinal', 'r11,76'),
        0x82232634: ('bne cr6,0x822329d8', 'skip', '822329D8'),
    },
    'sub_8229FC30': {
        0x8229FCC8: ('lwz r8,68(r9)', 'ordinal', 'r8,68'),
        0x8229FCE8: ('beq 0x8229fd10', 'aligned', ''),
    },
    'sub_822C09A0': {
        0x822C0A38: ('lwz r7,100(r1)', 'frame_integer', 'r7'),
        0x822C0D40: ('addi r11,r11,1', 'aligned', ''),
        0x822C0D44: ('addi r10,r10,-1', 'aligned', ''),
    },
    'sub_822C0F90': {
        0x822C1020: ('lwz r7,100(r1)', 'frame_integer', 'r7'),
        0x822C1320: ('addi r10,r10,-1', 'aligned', ''),
        0x822C1324: ('addi r11,r11,1', 'aligned', ''),
    },
    'sub_824C58F8': {
        0x824C592C: ('lwz r8,12(r31)', 'interval', 'r8'),
        0x824C594C: ('lwz r9,16(r31)', 'interval', 'r9'),
        0x824C5968: ('lwz r11,16(r31)', 'interval', 'r11'),
    },
    'sub_8224B750': {
        0x8224BA5C: ('fadds f11,f12,f13', 'frame_timer', 'f11,f13,1'),
    },
    'sub_8224F868': {},
    # Round 2: periodic AI decisions and mixed integer timers.
    'sub_8229FD40': {
        0x8229FDC8: ('fcmpu cr6,f13,f0', 'ai_lottery', ''),
        0x8229FE40: ('fadds f12,f13,f0', 'frame_timer', 'f12,f0,1'),
        0x8229FEE8: ('lwz r9,68(r11)', 'ordinal', 'r9,68'),
        0x8229FF0C: ('beq 0x8229ff34', 'aligned', ''),
    },
    'sub_822A0200': {
        0x822A0448: ('lwz r8,68(r9)', 'ordinal', 'r8,68'),
        0x822A0468: ('beq 0x822a0490', 'aligned', ''),
        0x822A05F0: ('bne cr6,0x822a0650', 'ai_waveform', ''),
        0x822A0610: ('lwz r6,68(r8)', 'ordinal', 'r6,68'),
        0x822A066C: ('lwz r6,68(r7)', 'ordinal', 'r6,68'),
        0x822A06DC: ('lwz r9,68(r3)', 'ordinal', 'r9,68'),
        0x822A07A8: ('lwz r5,68(r9)', 'ordinal', 'r5,68'),
    },
    'sub_822A0848': {
        0x822A0950: ('lwz r8,68(r9)', 'ordinal', 'r8,68'),
        0x822A0970: ('beq 0x822a0998', 'aligned', ''),
    },
    'sub_822A09C8': {
        0x822A0A68: ('lwz r8,68(r9)', 'ordinal', 'r8,68'),
        0x822A0A88: ('beq 0x822a0ab0', 'aligned', ''),
    },
    'sub_822A0E80': {
        0x822A101C: ('lwz r8,68(r9)', 'ordinal', 'r8,68'),
        0x822A103C: ('beq 0x822a1064', 'aligned', ''),
    },
    'sub_822A15D8': {
        0x822A1754: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1'),
        0x822A179C: ('lwz r9,68(r11)', 'ordinal', 'r9,68'),
        0x822A17C0: ('beq 0x822a17e8', 'aligned', ''),
    },
    'sub_822A1140': {
        0x822A11B0: ('lwz r8,68(r10)', 'ordinal', 'r8,68'),
        0x822A11BC: ('bne cr6,0x822a1200', 'skip', '822A1200'),
    },
    'sub_82309720': {
        0x82309810: ('bne 0x823098a4', 'skip', '823098A4'),
        0x82309804: ('lwz r8,84(r1)', 'frame_integer', 'r8'),
    },
    'sub_82316DE8': {
        0x82316E44: ('lbz r11,160(r31)', 'skip', '82316F50'),
        0x82316F70: ('lwz r9,84(r1)', 'frame_integer', 'r9'),
    },
    'sub_82387030': {
        0x823871C4: ('lwz r8,92(r1)', 'frame_integer', 'r8'),
    },
    'sub_823AD810': {
        0x823AD9AC: ('lwz r11,84(r1)', 'frame_integer', 'r11'),
    },
    'sub_824B08C0': {
        0x824B0CD4: ('lwz r10,84(r1)', 'frame_integer', 'r10'),
    },
    'sub_8229F1C0': {
        0x8229F4AC: ('bge cr6,0x8229f4ec', 'skip', '8229F4EC'),
        0x8229F560: ('ble cr6,0x8229f5b8', 'skip', '8229F5B8'),
        0x8229F78C: ('bge cr6,0x8229f7a8', 'skip', '8229F7A8'),
    },
    'sub_8223F780': {
        0x8223FAA0: ('fadds f11,f12,f13', 'frame_timer', 'f11,f13,1'),
        0x8223F870: ('lwz r9,84(r1)', 'frame_integer', 'r9'),
        0x8223F848: ('lfs f13,17236(r11)', 'scale', 'f13'),
    },
    'sub_822D3B20': {
        0x822D3B3C: ('addi r8,r10,1', 'increment', 'r8,r10'),
        0x822D3B50: ('lfs f13,20(r7)', 'scale', 'f13'),
    },
    'sub_8228FDA8': {
        0x8228FF58: ('lwz r9,68(r10)', 'ordinal', 'r9,68'),
        0x8228FF64: ('bne cr6,0x8228ff8c', 'skip', '8228FF8C'),
    },
    'sub_82296348': {
        0x822963C0: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1'),
        0x822964B4: ('lwz r9,68(r10)', 'ordinal', 'r9,68'),
        0x822964C0: ('bne cr6,0x82296784', 'skip', '82296784'),
    },
    'sub_822AEB90': {
        0x822AEBEC: ('lwz r9,68(r10)', 'ordinal', 'r9,68'),
        0x822AEBF8: ('bne cr6,0x822aec30', 'skip', '822AEC30'),
    },
    'sub_822AEC48': {
        0x822AEF08: ('lwz r9,68(r10)', 'ordinal', 'r9,68'),
        0x822AEF14: ('bne cr6,0x822aeff0', 'skip', '822AEFF0'),
        0x822AEF38: ('lwz r7,68(r9)', 'ordinal', 'r7,68'),
        0x822AEF50: ('bne 0x822aeff0', 'skip', '822AEFF0'),
        0x822AEFAC: ('lwz r6,68(r7)', 'ordinal', 'r6,68'),
        0x822AEFC4: ('bne 0x822aeff0', 'skip', '822AEFF0'),
    },
    'sub_822B3610': {
        0x822B3B70: ('lwz r9,68(r10)', 'ordinal', 'r9,68'),
        0x822B3B7C: ('bne cr6,0x822b3e0c', 'skip', '822B3E0C'),
    },
    'sub_822B9990': {
        0x822B9D3C: ('lwz r8,68(r10)', 'ordinal', 'r8,68'),
        0x822B9D48: ('bne cr6,0x822b9d7c', 'skip', '822B9D7C'),
    },
    'sub_822BC9C0': {
        0x822BCE58: ('lwz r9,68(r10)', 'ordinal', 'r9,68'),
        0x822BCE64: ('bne cr6,0x822bce88', 'skip', '822BCE88'),
        0x822BD078: ('addic. r11,r11,-1', 'addic_tick', 'r11'),
        0x822BD080: ('bgt 0x822bd420', 'skip', '822BD420'),
    },
    'sub_822C24D0': {
        0x822C2558: ('fsubs f11,f13,f12', 'frame_timer', 'f11,f13,-1'),
        0x822C2510: ('lwz r7,68(r8)', 'ordinal', 'r7,68'),
        0x822C2520: ('bne 0x822c2534', 'skip', '822C2534'),
    },
    'sub_8228E428': {
        0x8228E650: ('lfs f0,388(r29)', 'retention', 'f0'),
        0x8228E678: ('lvx128 v59,r31,r8', 'scale', 'v59'),
        0x8228E6B0: ('lvx128 v57,r31,r7', 'scale', 'v57'),
        0x8228E460: ('beq cr6,0x8228e480', 'skip', '8228E480'),
        0x8228E488: ('beq cr6,0x8228e4a8', 'skip', '8228E4A8'),
        0x8228E4B0: ('beq cr6,0x8228e4d0', 'skip', '8228E4D0'),
    },
    'sub_82308038': {
        0x8230917C: ('lfs f13,40(r9)', 'nominal_frame', 'f13'),
        0x82309400: ('lfs f13,40(r7)', 'nominal_frame', 'f13'),
    },
    'sub_82344E10': {
        0x82344EC4: ('addi r9,r11,-1', 'increment', 'r9,r11'),
    },
    'sub_82345B70': {
        0x82345C7C: ('addi r10,r10,-1', 'aligned', ''),
        0x82345C90: ('addi r10,r10,-1', 'aligned', ''),
        0x82345CA4: ('addi r10,r10,-1', 'aligned', ''),
        0x82345CB8: ('addi r10,r10,-1', 'aligned', ''),
        0x82345CCC: ('addi r10,r10,-1', 'aligned', ''),
        0x82345CE0: ('addi r10,r10,-1', 'aligned', ''),
    },
    'sub_82306900': {
        0x82306968: ('lwz r8,68(r10)', 'counter', 'r8,68'),
        0x82306A8C: ('lwz r7,68(r10)', 'counter', 'r7,68'),
    },
    'sub_823EEDF8': {
        0x823EEE68: ('lwz r7,76(r8)', 'playback_counter', 'r7,76'),
    },
    'sub_82489438': {
        0x824894A4: ('lwz r7,76(r8)', 'playback_counter', 'r7,76'),
    },
    'sub_823D2A78': {
        0x823D2AA8: ('fadds f8,f9,f0', 'frame_timer', 'f8,f0,1'),
        0x823D2A90: ('lfs f12,8(r3)', 'scale', 'f12'),
    },
    'sub_823C1A68': {
        0x823C222C: ('fsubs f9,f10,f11', 'frame_timer', 'f9,f10,-1'),
        0x823C21BC: ('lwz r9,68(r10)', 'ordinal', 'r9,68'),
        0x823C21C8: ('bne cr6,0x823c21f0', 'skip', '823C21F0'),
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
    'sub_823CEAF0': {
        0x823CECFC: ('fadds f11,f12,f13', 'frame_timer', 'f11,f13,1'),
        0x823CED6C: ('fadds f10,f11,f12', 'frame_timer', 'f10,f12,1'),
        0x823CEDAC: ('lwz r4,68(r7)', 'ordinal', 'r4,68'),
        0x823CEDC4: ('beq 0x823cede8', 'skip', '823CEDE8'),
    },
    'sub_824AE3E8': {
        0x824AE3E8: ('mflr r12', 'playback_tick', ''),
    },
    'sub_823FFB98': {
        0x823FFEDC: ('lwz r8,84(r31)', 'playback_integer', 'r8'),
    },
    'sub_82406620': {
        0x82406794: ('stfiwx f0,r31,r12', 'playback_aligned', ''),
    },
    'sub_82350E98': {
        0x82351154: ('lwz r11,68(r9)', 'ordinal', 'r11,68'),
        0x82351168: ('bne 0x823511d0', 'skip', '823511D0'),
    },
    'sub_823515E8': {
        0x8235177C: ('lwz r11,68(r9)', 'ordinal', 'r11,68'),
        0x82351790: ('bne 0x823517f8', 'skip', '823517F8'),
    },
    'sub_82353288': {
        0x823534FC: ('lwz r7,68(r8)', 'ordinal', 'r7,68'),
        0x82353510: ('bne 0x82353544', 'skip', '82353544'),
    },
    'sub_824AE728': {

    },
    'sub_824AE2A0': {

    },
    'sub_824A8600': {

    },
    'sub_824ACD78': {

    },
    'sub_824AD880': {

    },
    'sub_824A7EE0': {

    },
    'sub_824A82C8': {

    },
    'sub_824A8EA0': {

    },
    'sub_824AD800': {

    },
    'sub_824ACF78': {

    },
    'sub_8249AC48': {

    },
    'sub_824AE9B0': {

    },
    'sub_822B8800': {
        0x822B896C: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1'),
        0x822B8BE4: ('lfs f10,40(r10)', 'nominal_frame', 'f10'),
        0x822B8BFC: ('lfs f8,40(r9)', 'nominal_frame', 'f8'),
        0x822B8C10: ('lfs f9,40(r10)', 'nominal_frame', 'f9'),
        0x822B8C28: ('lfs f7,40(r9)', 'nominal_frame', 'f7'),
    },
    'sub_822B8D70': {
        0x822B8FD8: ('lfs f11,40(r10)', 'nominal_frame', 'f11'),
        0x822B8FEC: ('lfs f9,40(r9)', 'nominal_frame', 'f9'),
        0x822B9000: ('lfs f12,40(r10)', 'nominal_frame', 'f12'),
        0x822B9010: ('lfs f10,40(r9)', 'nominal_frame', 'f10'),
    },
    'sub_82379B30': {
        0x82379BE0: ('lfs f0,20(r10)', 'scale', 'f0'),
        0x82379CB8: ('lfs f12,20(r9)', 'scale', 'f12'),
        0x82379D10: ('lfs f12,20(r9)', 'scale', 'f12'),
        0x82379C20: ('lfs f0,17236(r10)', 'lerp_alpha', 'f0'),
    },
    'sub_82379D40': {
        0x8237A0CC: ('lfs f9,20(r8)', 'scale', 'f9'),
        0x8237A084: ('lfs f0,8804(r10)', 'scale', 'f0'),
    },
    'sub_82280828': {
        0x82280934: ('lwz r9,68(r9)', 'counter', 'r9,68'),
    },
    'sub_822820F0': {
        0x82282114: ('lwz r10,68(r10)', 'counter', 'r10,68'),
    },
    'sub_822B4CE8': {
        0x822B4D3C: ('lwz r10,68(r7)', 'counter', 'r10,68'),
    },
    'sub_823D3D00': {
        0x823D40B8: ('lwz r7,68(r8)', 'ordinal', 'r7,68'),
        0x823D40C4: ('bne cr6,0x823d40ec', 'skip', '823D40EC'),
    },
    'sub_823D5350': {
        0x823D5700: ('lwz r7,68(r8)', 'ordinal', 'r7,68'),
        0x823D570C: ('bne cr6,0x823d5734', 'skip', '823D5734'),
    },
    'sub_823D8670': {
        0x823D86FC: ('lwz r9,68(r10)', 'ordinal', 'r9,68'),
        0x823D8708: ('bne cr6,0x823d8734', 'skip', '823D8734'),
    },
    # Round 3: coupled scripted counters, launcher integration, boarding direction.
    'sub_822BF070': {},  # Authored thresholds consume the corrected +1572 ordinal.
    'sub_822C03D0': {
        0x822C093C: ('addi r11,r11,1', 'aligned', ''),
        0x822C0940: ('addi r10,r10,-1', 'aligned', ''),
    },
    'sub_822C1520': {
        0x822C17BC: ('addi r11,r11,1', 'aligned', ''),
        0x822C17C0: ('addi r10,r10,-1', 'aligned', ''),
    },
    'sub_822BF540': {
        0x822BF948: ('bne cr6,0x822bf9c4', 'skip', '822BF9C4'),
        0x822BF9DC: ('bne cr6,0x822bfa64', 'skip', '822BFA64'),
        0x822BFA74: ('bne cr6,0x822bfb14', 'skip', '822BFB14'),
        0x822BFB24: ('bne cr6,0x822bfb8c', 'skip', '822BFB8C'),
        0x822BFB9C: ('bne cr6,0x822bfc18', 'skip', '822BFC18'),
    },
    'sub_8238E278': {
        0x8238E420: ('lfs f13,26980(r11)', 'lerp_alpha', 'f13'),
        0x8238E468: ('lfs f0,0(r27)', 'scale', 'f0'),
        0x8238E484: ('lfs f10,104(r30)', 'scale', 'f10'),
        0x8238E48C: ('fadds f8,f9,f12', 'launcher_displacement', 'f8,f12'),
        0x8238E4B8: ('fadds f3,f9,f7', 'launcher_displacement', 'f3,f7'),
        0x8238E540: ('bne cr6,0x8238e5c8', 'skip', '8238E5C8'),
    },
    'sub_82370A08': {
        0x82370C8C: ('lwz r11,132(r7)', 'boarding_filter_callback', ''),
        0x82370C94: ('bctrl', 'aligned', ''),
        0x82370CEC: ('stvx128 v12,r0,r30', 'aligned', ''),
    },
    # Round 4: nominal decisions stay atomic; continuous motion uses fractional dt.
    'sub_8229C800': {
        0x8229C840: ('lis r11,-31771', 'skip', '8229CBDC'),
        0x8229CB4C: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1'),
        0x8229CBD4: ('fadds f12,f13,f0', 'frame_timer', 'f12,f0,1'),
    },
    'sub_8229A5C8': {
        0x8229A5C8: ('lbz r3,2037(r3)', 'decision_result', 'r3'),
    },
    'sub_822BBA10': {
        0x822BBCFC: ('lfs f13,2344(r31)', 'scale', 'f13'),
        0x822BBDC8: ('lfs f0,-4500(r9)', 'retention', 'f0'),
    },
    'sub_8238D6A0': {
        0x8238DA68: ('lfs f9,1916(r31)', 'scale', 'f9'),
        0x8238DA8C: ('lfs f0,26980(r10)', 'lerp_alpha', 'f0'),
    },
    'sub_8238DAD0': {
        0x8238DD90: ('lfs f13,26980(r11)', 'lerp_alpha', 'f13'),
        0x8238DDDC: ('lfs f11,1916(r31)', 'scale', 'f11'),
        0x8238DE1C: ('lfs f4,1916(r31)', 'scale', 'f4'),
        0x8238DF34: ('lfs f11,1916(r31)', 'scale', 'f11'),
        0x8238DF70: ('lfs f4,1916(r31)', 'scale', 'f4'),
    },
    'sub_823BD948': {
        0x823BD9D0: ('lwz r7,68(r8)', 'counter', 'r7,68'),
        0x823BDE20: ('lwz r11,68(r10)', 'counter', 'r11,68'),
    },
    'sub_823CBD60': {
        0x823CBDF8: ('fadds f11,f12,f13', 'frame_timer', 'f11,f13,1'),
        0x823CBE08: ('lfs f9,40(r3)', 'nominal_frame', 'f9'),
        0x823CBE68: ('lfs f12,-4576(r10)', 'scale', 'f12'),
    },
    'sub_822A0B70': {
        0x822A0C34: ('fsubs f12,f0,f13', 'frame_timer', 'f12,f0,-1'),
        0x822A0C60: ('beq cr6,0x822a0ca0', 'ai_action', ''),
    },
    'sub_8228E378': {
        0x8228E3D4: ('lfs f10,40(r11)', 'nominal_frame', 'f10'),
        0x8228E3F0: ('stw r9,388(r3)', 'aligned', ''),
    },
    'sub_822DF430': {
        0x822DF510: ('cmplwi cr6,r9,0', 'skip', '822DF900'),
        0x822DF61C: ('lfs f9,40(r6)', 'nominal_frame', 'f9'),
    },
    'sub_8230B248': {
        0x8230BA10: ('lwz r9,24(r7)', 'skip', '8230BA8C'),
        0x8230BA48: ('lfs f12,40(r9)', 'nominal_frame', 'f12'),
        0x8230BA24: ('lwz r9,84(r1)', 'frame_integer', 'r9'),
    },
    'sub_8231F5F8': {
        0x8231F82C: ('frsp f5,f6', 'nominal_frame', 'f5'),  # Round 11: launch step stored to rider+352; 0x822AB840 already scales it.
        0x8231F8E4: ('lwz r9,100(r1)', 'frame_integer', 'r9'),
        0x8231F8FC: ('addi r11,r29,192', 'skip', '823202F4'),
        0x8231FDAC: ('lfs f9,40(r7)', 'nominal_frame', 'f9'),
    },
    'sub_82321370': {
        0x823217F0: ('lfs f12,40(r8)', 'nominal_frame', 'f12'),
    },
    'sub_82321BD8': {
        0x82322084: ('lwz r11,84(r1)', 'frame_integer', 'r11'),
        0x82322244: ('lwz r10,84(r1)', 'frame_integer', 'r10'),
        0x82322154: ('lfs f8,40(r4)', 'nominal_frame', 'f8'),  # Round 11: release step stored to rider+352; 0x822AB840 already scales it.
    },
    'sub_823302F8': {
        0x82330380: ('lwz r8,68(r10)', 'counter', 'r8,68'),
        0x823304DC: ('lwz r7,68(r10)', 'counter', 'r7,68'),
    },
    'sub_82338028': {
        0x8233809C: ('lwz r8,68(r9)', 'ordinal', 'r8,68'),
        0x823380AC: ('bne 0x82338228', 'skip', '82338228'),
    },
    'sub_8227FC68': {},  # Resolves the racer object and invokes its rank getter.
    'sub_823B8E98': {},  # Pure rank getter: object+76 -> record+856.
    'sub_823B7C08': {},  # Creates the concrete racer objects used by the getter.
    'sub_8229C2D8': {},  # Re-evaluates item mode1876 before ordinary action-FSM dispatch.
    'sub_8227F508': {},  # Initializes item lockout +100 to literal zero.
    'sub_8230AA40': {},  # Clears twelve nominal course-timer slots at object+508.
    'sub_8231EA88': {},  # Contact entry writes state1 and seeds its halfword timer to3.
    'sub_8230D100': {},  # Constructs rule timestamp slots and the unresolved +380 timer owner.
    'sub_822DE4F8': {},  # Writes attached-effect nominal lifetime +512.
    'sub_82330510': {},  # Resets the rule's twelve timestamp slots to literal zero.
    'sub_82337920': {},  # Effect-85 period producer: literal 10 nominal frames.
    'sub_82337B28': {},  # Effect-85 period changes: literal 10 / 20 nominal frames.
    # Round 6: charge, swimming interval/boost, and the rider overlay lifetime.
    'sub_822B60F8': {
        0x822B6440: ('add r11,r10,r11', 'aligned', ''),
    },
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
    'sub_82432598': {
        0x82432668: ('addi r11,r11,1', 'aligned', ''),
    },
    'sub_82434238': {
        0x82434308: ('lfs f0,-24324(r11)', 'scale', 'f0'),
        0x82434358: ('addi r11,r11,1', 'aligned', ''),
    },
    'sub_82448F18': {
        0x82449024: ('lfs f0,0(r9)', 'lerp_alpha', 'f0'),
    },
    # Round 7 (Claude subagent analysis, bench\LOGIC_RATE_FEEDBACK.md x3 items 3 and 11).
    'sub_822A9F58': {
        0x822AA298: ('beq cr6,0x822aa2d0', 'state0_displacement', ''),  # Rider state 0 route displacement.
    },
    'sub_822EFCA0': {
        0x822EFD6C: ('addi r11,r11,255', 'aligned', ''),  # Dash panel lockout bytes: -1 per nominal frame.
    },
    'sub_82328908': {
        0x82328B98: ('lfs f0,276(r30)', 'scale', 'f0'),  # Attracted ring step: rider speed per nominal frame.
    },
    'sub_8238DFB0': {
        0x8238E134: ('lfs f13,26980(r11)', 'lerp_alpha', 'f13'),  # Same 0.8 yaw alpha as its sibling states.
    },
    'sub_8232E300': {
        0x8232E8D4: ('addi r11,r11,1', 'aligned', ''),  # 60-frame wait counter at +496.
    },
    # Round 8: map objects bob as base + A*sin(k * raw clock +68/+72); UV scrolls and the speedometer jitter.
    'sub_82309490': {0x82309568: ('lfs f13,72(r9)', 'counter_float', 'f13')},
    'sub_8235CE60': {0x8235CF78: ('lfs f13,72(r11)', 'counter_float', 'f13')},
    'sub_8235C710': {0x8235C7B0: ('lfs f13,72(r11)', 'counter_float', 'f13')},
    'sub_8235D5E0': {0x8235D680: ('lfs f13,72(r11)', 'counter_float', 'f13')},
    'sub_8230A020': {0x8230A118: ('add r11,r11,r29', 'counter_term', 'r11,r29')},
    'sub_823311A8': {
        0x82331274: ('add r4,r11,r30', 'counter_term', 'r4,r30'),
        0x82331350: ('lfs f30,0(r29)', 'scale', 'f30'),  # UV scroll per step.
    },
    'sub_822F11B8': {0x822F13B8: ('lfs f0,8804(r10)', 'scale', 'f0')},  # UV scroll per raw +68 change.
    'sub_82309DB0': {0x82309F60: ('lfs f13,-24324(r11)', 'scale', 'f13')},  # Fade-in per call.
    'sub_823F8358': {
        0x823F85CC: ('lwz r4,68(r5)', 'ordinal', 'r4,68'),  # Flipbook on raw68 % 3.
        0x823F85E8: ('li r9,1', 'decision_result', 'r9'),
        0x823F8654: ('stfs f11,48(r24)', 'aligned', ''),
        0x823F86B8: ('stfs f11,48(r24)', 'aligned', ''),
        0x823F889C: ('stfs f11,28(r24)', 'aligned', ''),  # Spring velocity.
        0x823F88AC: ('stfs f13,24(r24)', 'aligned', ''),  # Spring scale.
        0x823F89D8: ('lwz r11,0(r24)', 'skip', '823F8AC4'),  # rand() % 4 jitter only on the nominal step.
    },
    # HUD panel draw: in rider modes 3 and 11 (super form) two rand(10) jitter offsets are rewritten every call;
    # keep the previous offsets on unaligned steps (the rand calls stay, the panels shake at the nominal rate).
    'sub_823F9568': {
        0x823F974C: ('stw r3,0(r28)', 'aligned', ''),
        0x823F9764: ('stw r3,0(r27)', 'aligned', ''),
    },
    # Dolphin tow (Dolphin Resort variant 2): the dolphin path advanced dt*dt*speed while the towed rider's path
    # advances dt*speed, so above x1 the dolphin fell behind and the rider turned to face it.
    'sub_8234E820': {0x8234F3A4: ('fmuls f13,f0,f0', 'float_copy', 'f13,f0')},
    'sub_8234B160': {0x8234B1E4: ('lfs f12,1464(r21)', 'scale', 'f12')},  # Post-release speed gain per call.
    # Race chase camera: yaw and pitch smoothing alpha 1/(preset*2 + settle) applied once per step.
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
    # Pause/results ring update, once per guest frame: the spin (+1116, clamped 3 degrees per call) with its index
    # commit (+1124/+1128), the offset decay (+1132) and the opening/layout lerps. The race pause keeps the rate
    # active but core::logic_rate_aligned() is false while paused, so these use the playback cadence (clock +76).
    'sub_823F2EC8': {
        0x823F3398: ('stfs f13,1116(r31)', 'playback_aligned', ''),
        0x823F33E8: ('stw r10,1124(r31)', 'playback_aligned', ''),
        0x823F33EC: ('stw r9,1128(r31)', 'playback_aligned', ''),
        0x823F3480: ('stfs f12,1132(r31)', 'playback_aligned', ''),
        0x823F2F80: ('stfs f11,1104(r31)', 'playback_aligned', ''),
        0x823F2F94: ('stfs f7,1008(r31)', 'playback_aligned', ''),
        0x823F2FA8: ('stfs f3,1012(r31)', 'playback_aligned', ''),
        0x823F2FBC: ('stfs f13,1016(r31)', 'playback_aligned', ''),
        0x823F2FD0: ('stfs f9,1024(r31)', 'playback_aligned', ''),
        0x823F2FE4: ('stfs f5,1028(r31)', 'playback_aligned', ''),
        0x823F2FF8: ('stfs f1,1032(r31)', 'playback_aligned', ''),
        0x823F300C: ('stfs f11,1040(r31)', 'playback_aligned', ''),
        0x823F3020: ('stfs f7,1044(r31)', 'playback_aligned', ''),
        0x823F3034: ('stfs f3,1048(r31)', 'playback_aligned', ''),
    },
    # Round 9: Rocky Ridge mine cart. The lever angle (+356) adds a velocity (target-angle)/T once per step while its
    # timer counts down by clock +40, so above x1 every lean change overshot; cart speed (+556) is per nominal frame.
    'sub_8235AA48': {
        0x8235AB44: ('lfs f13,360(r31)', 'scale', 'f13'),  # Lever angular velocity.
        0x8235ACD0: ('lfs f12,2668(r10)', 'scale', 'f12'),  # Centred pump acceleration and cap back-off.
        0x8235AD04: ('lfs f0,712(r10)', 'scale', 'f0'),  # Curve acceleration.
        0x8235AD2C: ('lfs f0,1972(r10)', 'scale', 'f0'),  # Wrong-lean deceleration.
    },
    'sub_8235B0B0': {0x8235B1F0: ('lfs f6,556(r31)', 'scale', 'f6')},  # Junction segment advance by raw speed.
    'sub_8235B208': {0x8235B21C: ('lfs f13,556(r3)', 'scale', 'f13')},  # Bump segment advance by raw speed.
    # Round 11: body procedural nodes (component vt[2], once per step): phase += K*|speed| with no clock.
    # Scale K so the quill/ear/tail flutter frequency is per nominal frame; amplitudes are instantaneous.
    'sub_822957B0': {0x8229581C: ('lfs f0,-19296(r10)', 'scale', 'f0')},  # Sonic, phase +32, K=30 deg.
    'sub_82294C88': {0x82294CF4: ('lfs f0,-19296(r10)', 'scale', 'f0')},  # Shadow.
    'sub_822967E0': {0x8229684C: ('lfs f0,-19296(r10)', 'scale', 'f0')},  # Super Sonic, phase +44.
    'sub_82293B50': {0x82293BC4: ('lfs f0,-19296(r10)', 'scale', 'f0')},  # Knuckles (also the kept-body Super component).
    'sub_82296D40': {0x82296DC0: ('lfs f0,-15064(r25)', 'scale', 'f0')},  # Tails, K=10 deg.
    'sub_82293568': {0x822935E8: ('lfs f0,-19296(r11)', 'scale', 'f0')},  # Amy.
    'sub_82295D08': {0x82295D74: ('lfs f0,-19296(r10)', 'scale', 'f0')},  # Storm.
    'sub_82297768': {0x822977FC: ('lfs f11,30444(r29)', 'scale', 'f11')},  # Wave.
    'sub_82292F48': {0x82292FB8: ('lfs f12,0(r30)', 'scale', 'f12')},  # Eggman.
    'sub_822926C8': {0x82292734: ('lfs f0,-19296(r10)', 'scale', 'f0')},  # Cream.
    'sub_822951E0': {0x82295254: ('lfs f0,-788(r8)', 'scale', 'f0')},  # Silver, K=20 deg.
    'sub_82292140': {0x822921AC: ('lfs f0,-19296(r10)', 'scale', 'f0')},  # Blaze.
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
    # Round 13: course gimmick scan (pinned course-gimmick operations).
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
    # Round 11: Final Factory lift carrier: moves its rider by a fixed step per call and ends at a position threshold.
    # The rail sub_822EBA98 stays unscaled: scaled, CPU riders (moving every other step there) missed the carrier's rise
    # window and filled its four seats for good (observed boarding window).
    'sub_822EB1F0': {
        0x822EB3B4: ('lfs f13,84(r31)', 'scale', 'f13'),
        0x822EB490: ('lfs f13,84(r31)', 'scale', 'f13'),
        0x822EB52C: ('lfs f13,84(r31)', 'scale', 'f13'),
    },
}

# Round 13: gimmick sites added to functions an earlier round already adapted.
ROUND13_EXTENSIONS = {
    'sub_82350E98': {
        0x82351278: ('lfs f0,712(r25)', 'scale', 'f0'),
        0x82350F6C: ('addi r7,r11,1', 'increment', 'r7,r11'),
        0x82350F8C: ('mr r4,r23', 'skip', '8235113C'),
    },
    'sub_823515E8': {
        0x823516B8: ('lfs f0,1972(r25)', 'scale', 'f0'),
        0x823516C4: ('lfs f0,-928(r11)', 'scale', 'f0'),
    },
    'sub_82353288': {
        0x823532B8: ('addi r7,r10,1', 'increment', 'r7,r10'),
        0x823532E0: ('lis r9,-32231', 'skip', '82353544'),
    },
}
for _name, _sites in ROUND13_EXTENSIONS.items():
    SITES[_name].update(_sites)

# Dominating straight-line entry after original early-return paths. The complete
# body hash and this instruction are both checked before moving the snapshot.
SNAPSHOT_STARTS = {
    'sub_8238E7B8': (0x8238E83C, 'lis r11,-32232'),
    'sub_8229FC30': (0x8229FC70, 'addi r29,r31,1688'),
    'sub_8229FD40': (0x8229FD80, 'addi r30,r31,1688'),
    'sub_822A0200': (0x822A0268, 'addi r28,r22,192'),
    'sub_822A0848': (0x822A0884, 'addi r28,r30,192'),
    'sub_822A09C8': (0x822A0A04, 'addi r29,r31,1688'),
    'sub_822A0E80': (0x822A0EE0, 'addi r29,r24,192'),
    'sub_822A15D8': (0x822A161C, 'addi r30,r24,192'),
    'sub_822A1140': (0x822A11AC, 'lwz r10,24(r9)'),
    'sub_822C24D0': (0x822C2500, 'lis r11,-31771'),
    'sub_823D2A78': (0x823D2A84, 'lis r11,-31771'),
    'sub_822A0B70': (0x822A0BD8, 'addi r25,r29,192'),
}


DATA_PINS = {
    0x82183D50: 0x3D8F5C29,  # Wiping-hand interpolation alpha 0.07.
    0x82196BB4: 0x3F7D70A4,  # Rider oscillator amplitude retention 0.99.
    0x82197448: 0x3C638E39,  # Swimming acceleration per nominal tick.
    0x8218EE20: 0x3C17B426,  # Swimming deceleration per nominal tick.
    0x8218D9BC: 0x3D1CC2B0,  # Rider overlay fade increment.
    0x821AA774: 0x829337A8, 0x821AA78C: 0x8249A7E8, 0x821AA7F4: 0x824B2850,
    0x821A9C78: 0x829337A8, 0x821A9C90: 0x8249A7E8, 0x821A9CF8: 0x824B2850,
    0x82174354: 0x3D4CCCCD,  # Original 0.05 smoothing coefficient.
    # Timeline evaluation, ticking, reset, and authored event dispatch.
    0x821AA118: 0x824ACD78, 0x821AA120: 0x824AE728,
    0x821AA114: 0x8249AC48, 0x821AA128: 0x824AD880,
    0x821AA134: 0x824ACF78, 0x821AA138: 0x824AE9B0,
    0x821AA13C: 0x824AD800, 0x821AA144: 0x824A7EE0,
    0x82180884: 0x40000000,  # Launcher constant displacement 2.0.
    0x8218B598: 0x3E4CCCCD,  # Boarding direction weight 0.2, once per nominal tick.
    0x82196964: 0x3F4CCCCD,  # Launcher yaw alpha 0.8.
    0x8218EE6C: 0x3F666666,  # Scripted velocity retention 0.9.
    0x821A4CCC: 0x823B8E98,  # All three concrete racer virtual+16 rank getters.
    0x821A4CF4: 0x823B8E98,
    0x821A4D1C: 0x823B8E98,
    0x821A1F50: 0x8229A5C8,  # AI controller+96 exposes the lottery decision.
}


def verify_logic_rate_image(path):
    fields = dict(line.split('\t') for line in (path / 'image.tsv').read_text().splitlines())
    base = int(fields['base'])
    with (path / 'image.bin').open('rb') as image:
        for address, expected in DATA_PINS.items():
            if address < base:
                raise ValueError('logic-rate image base changed')
            image.seek(address - base)
            if image.read(4) != struct.pack('>I', expected):
                raise ValueError(f'logic-rate data pin changed: {address:08X}')


def rewrite_logic_rate(body, name, func_census=False):
    if name not in SITES:
        return body
    guard = 'logic_rate_guard'
    instructions = list(INSTRUCTION.finditer(body))
    normalized = '\n'.join(m[1].strip() for m in instructions) + '\n'
    if hashlib.sha256(normalized.encode()).hexdigest() != PINS[name]:
        raise ValueError('logic-rate instruction body changed: ' + name)
    start = int(name[4:], 16)
    edits = []
    for pc, (instruction, operation, operand) in SITES[name].items():
        index = (pc - start) // 4
        site = instructions[index]
        if site[1].strip() != instruction:
            raise ValueError(f'logic-rate site changed: {pc:08X}')
        begin = site.end() + 1
        end = instructions[index + 1].start() if index + 1 < len(instructions) else len(body)
        label = re.search(r'^loc_[0-9A-F]+:', body[begin:end], re.M)
        if label:
            end = begin + label.start()
        original = body[begin:end]
        cadence = 'core::logic_rate_playback_step()' if operation.startswith('playback_') else 'core::logic_rate_aligned()'
        aligned = 'core::logic_rate() == 1 || ' + cadence
        if operation in ('aligned', 'playback_aligned'):
            replacement = f'\tif ({aligned}) {{\n' + original + '\t}\n'
        elif operation == 'addic_tick':
            replacement = f'\tif ({aligned}) {{\n' + original + f'\t}}\n\tif (core::logic_rate() > 1 && !core::logic_rate_aligned()) {{\n\t\tctx.xer.ca = 0;\n\t\tctx.cr0.compare<int32_t>(ctx.{operand}.s32, 0, ctx.xer);\n\t}}\n'
        elif operation == 'playback_tick':
            replacement = '\tif (core::logic_rate() > 1 && !core::logic_rate_playback_step()) {\n\t\tctx.r3.u64 = 0;\n\t\treturn;\n\t}\n' + original
        elif operation == 'increment':
            dest, source = operand.split(',')
            replacement = f'\tif ({aligned}) {{\n' + original + f'\t}}\n\tif (core::logic_rate() > 1 && !core::logic_rate_aligned()) {{\n\t\tctx.{dest}.u64 = ctx.{source}.u64;\n\t}}\n'
        elif operation == 'skip':
            target = 'loc_' + operand
            if not re.search(r'^' + target + ':', body, re.M):
                raise ValueError('logic-rate exit missing: ' + target)
            replacement = f'\tif (core::logic_rate() > 1 && !core::logic_rate_aligned()) goto {target};\n' + original
        elif operation == 'scale':
            if operand.startswith('v'):
                scaled = '\n\t\t'.join(f'ctx.{operand}.f32[{i}] /= core::logic_rate();' for i in range(4))
            else:
                scaled = f'ctx.{operand}.f64 /= core::logic_rate();'
            replacement = original + f'\tif (core::logic_rate() > 1) {{\n\t\t{scaled}\n\t}}\n'
        elif operation in ('counter', 'ordinal'):
            register, offset = operand.split(',')
            args = offset if operation == 'ordinal' and offset != '68' else f'{offset}, ctx.{register}.u32'
            replacement = original + f'\tif (core::logic_rate() > 1) {{\n\t\tctx.{register}.u64 = logic_rate_state.{operation}({args});\n\t}}\n'
        elif operation == 'playback_counter':
            register, _ = operand.split(',')
            replacement = original + f'\tif (core::logic_rate() > 1) {{\n\t\tctx.{register}.u64 = logic_rate_state.playback_counter(ctx.{register}.u32);\n\t}}\n'
        elif operation in ('frame_integer', 'playback_integer'):
            replacement = original + f'\tif (core::logic_rate() > 1) {{\n\t\tctx.{operand}.u64 = {cadence};\n\t}}\n'
        elif operation == 'nominal_frame':
            replacement = original + f'\tif (core::logic_rate() > 1) {{\n\t\tctx.{operand}.f64 = 1.0;\n\t}}\n'
        elif operation == 'lerp_alpha':
            replacement = original + f'\tif (core::logic_rate() > 1) {{\n\t\tctx.{operand}.f64 = core::logic_rate_lerp_alpha(ctx.{operand}.f64, core::logic_rate());\n\t}}\n'
        elif operation == 'retention':
            replacement = original + f'\tif (core::logic_rate() > 1) {{\n\t\tctx.{operand}.f64 = 1.0 - core::logic_rate_lerp_alpha(1.0 - ctx.{operand}.f64, core::logic_rate());\n\t}}\n'
        elif operation == 'float_copy':
            dest, source = operand.split(',')
            replacement = original + f'\tif (core::logic_rate() > 1) ctx.{dest}.f64 = ctx.{source}.f64;\n'
        elif operation == 'frame_timer':
            dest, source, direction = operand.split(',')
            if dest == source or direction not in ('1', '-1', '2'):
                raise ValueError('logic-rate frame timer operands changed: ' + operand)
            replacement = original + f'\tif (core::logic_rate() > 2) ctx.{dest}.f64 = core::logic_rate_frame_timer(ctx.{source}.f64, ctx.{dest}.f64, {direction}, core::logic_rate());\n'
        elif operation == 'decision_result':
            replacement = original + f'\tif (core::logic_rate() > 1 && !core::logic_rate_aligned()) ctx.{operand}.u64 = 0;\n'
        elif operation == 'ai_lottery':
            # Keep fractional elapsed accounting while the draw and all decision mutations wait.
            replacement = ('\tif (core::logic_rate() > 1 && !core::logic_rate_aligned() && ctx.f13.f64 < ctx.f0.f64) {\n'
                           '\t\ttemp.u32 = PPC_LOAD_U32(PPC_LOAD_U32(ctx.r9.u32 + 24) + 40);\n'
                           '\t\ttemp.f32 = float(ctx.f13.f64 + double(temp.f32));\n'
                           '\t\tif (core::logic_rate() > 2) temp.f32 = float(core::logic_rate_frame_timer(ctx.f13.f64, double(temp.f32), 1, core::logic_rate()));\n'
                           '\t\tPPC_STORE_U32(ctx.r31.u32 + 2012, temp.u32);\n'
                           '\t}\n'
                           '\tif (core::logic_rate() > 1 && !core::logic_rate_aligned()) goto loc_8229FECC;\n') + original
        elif operation == 'ai_waveform':
            # The previous input record is copied each substep: hold the nominal waveform.
            replacement = ('\tif (core::logic_rate() > 1 && !core::logic_rate_aligned()) {\n'
                           '\t\tconst uint32_t records = PPC_LOAD_U32(ctx.r31.u32);\n'
                           '\t\tconst uint32_t current = records + 84 * PPC_LOAD_U32(ctx.r31.u32 + 8);\n'
                           '\t\tconst uint32_t previous = records + 84 * PPC_LOAD_U32(ctx.r31.u32 + 12);\n'
                           '\t\tPPC_STORE_U8(current + 76, PPC_LOAD_U8(previous + 76));\n'
                           '\t\tPPC_STORE_U8(current + 78, PPC_LOAD_U8(previous + 78));\n'
                           '\tgoto loc_822A07F8;\n\t}\n') + original
        elif operation == 'ai_action':
            replacement = ('\tif (core::logic_rate() > 1 && !core::logic_rate_aligned()) {\n'
                           '\t\tconst uint32_t records = PPC_LOAD_U32(ctx.r31.u32 + 16);\n'
                           '\t\tconst uint32_t current = records + 84 * PPC_LOAD_U32(ctx.r31.u32 + 24);\n'
                           '\t\tconst uint32_t previous = records + 84 * PPC_LOAD_U32(ctx.r31.u32 + 28);\n'
                           '\t\tPPC_STORE_U32(current + 4, PPC_LOAD_U32(current + 4) | (PPC_LOAD_U32(previous + 4) & 0x30000));\n'
                           '\tgoto loc_822A0DA0;\n\t}\n') + original
        elif operation == 'launcher_displacement':
            dest, position = operand.split(',')
            # Subdivide v'=v+a, p'=p+v' without changing its nominal-frame endpoint.
            replacement = original + f'\tif (core::logic_rate() > 1) {{\n\t\tctx.{dest}.f64 = double(float(ctx.{position}.f64 + (ctx.f9.f64 + ctx.f10.f64 * (core::logic_rate() - 1) * 0.5) / core::logic_rate()));\n\t}}\n'
        elif operation == 'interval':
            replacement = original + f'\tif (core::logic_rate() > 1 && ctx.r31.u32 == 0x83E53870) {{\n\t\tctx.{operand}.u64 = core::logic_rate_interval(ctx.{operand}.u32, core::logic_rate());\n\t}}\n'
        elif operation == 'boarding_callback':
            replacement = original + '\tif (core::logic_rate() > 1 && ((ctx.r11.u32 != 0x821AA770 && ctx.r11.u32 != 0x821A9C74) || ctx.r10.u32 != 0x824B2850)) {\n\t\tcore::' + guard + '(0x82370714, "logic-rate boarding callback changed");\n\t}\n'
        elif operation == 'boarding_filter_callback':
            replacement = original + '\tif (core::logic_rate() > 1 && ((ctx.r7.u32 != 0x821AA770 && ctx.r7.u32 != 0x821A9C74) || ctx.r11.u32 != 0x824B2850)) {\n\t\tcore::' + guard + '(0x82370C94, "logic-rate boarding filter callback changed");\n\t}\n'
        elif operation == 'boarding_alpha':
            replacement = original + '\tif (core::logic_rate() > 1) {\n\t\tctx.f1.f64 = core::logic_rate_boarding_alpha(ctx.f0.f64, core::logic_rate());\n\t}\n'
        elif operation == 'counter_term':
            # dest = dest - src + nominal(src): keeps a per-instance offset added to raw clock +68; a stale copy clamps.
            dest, source = operand.split(',')
            replacement = original + (
                '\tif (core::logic_rate() > 1) {\n'
                f'\t\tconst uint32_t raw = int32_t(ctx.{source}.u32 - logic_rate_state.source[1]) < 0 ? logic_rate_state.source[1] : ctx.{source}.u32;\n'
                f'\t\tctx.{dest}.u64 = uint32_t(ctx.{dest}.u32 - ctx.{source}.u32 + logic_rate_state.counter(68, raw));\n'
                '\t}\n')
        elif operation == 'counter_float':
            # Clock +72 is the float copy of +68 (exact below 2^24): map it like counter 68.
            replacement = original + (
                '\tif (core::logic_rate() > 1) {\n'
                f'\t\tconst uint32_t raw = uint32_t(ctx.{operand}.f64);\n'
                f'\t\tctx.{operand}.f64 = double(float(logic_rate_state.counter(68, int32_t(raw - logic_rate_state.source[1]) < 0 ? logic_rate_state.source[1] : raw)));\n'
                '\t}\n')
        elif operation == 'state0_displacement':
            # State 0 skips the clock +40 multiply (one nominal frame per call): divide its three components instead.
            scaled = ''.join(f'\t\ttemp.u32 = PPC_LOAD_U32(ctx.r1.u32 + {offset});\n'
                             '\t\ttemp.f32 = float(double(temp.f32) / core::logic_rate());\n'
                             f'\t\tPPC_STORE_U32(ctx.r1.u32 + {offset}, temp.u32);\n' for offset in (96, 100, 104))
            replacement = '\tif (core::logic_rate() > 1 && ctx.cr6.eq) {\n' + scaled + '\t}\n' + original
        else:
            raise ValueError('unknown logic-rate operation: ' + operation)
        edits.append((begin, end, replacement))
    for begin, end, replacement in sorted(edits, reverse=True):
        body = body[:begin] + replacement + body[end:]
    if edits:
        # Register localization places its declarations directly after the prologue line.
        prologue = '\tPPC_FUNC_PROLOGUE();\n'
        if not body.startswith(prologue):
            raise ValueError('logic-rate body lacks the leading prologue: ' + name)
        mask = 0
        for _, operation, operand in SITES[name].values():
            if operation in ('aligned', 'addic_tick', 'increment', 'skip', 'frame_integer',
                             'decision_result', 'ai_lottery', 'ai_waveform', 'ai_action'):
                mask |= 1
            if operation in ('counter', 'ordinal'):
                offset = int(operand.split(',')[1])
                mask |= 1 << ((1 if operation == 'counter' else 4) + (offset - 56) // 10)
            if operation in ('counter_term', 'counter_float'):
                mask |= 1 << 2  # counter 68
            if operation.startswith('playback_'):
                mask |= 0x80
            if operation == 'playback_counter':
                mask |= 0x08
        capture = f'\tconst auto logic_rate_state = core::logic_rate_snapshot<0x{mask:02X}>();\n'
        if name in SNAPSHOT_STARTS:
            pc, expected = SNAPSHOT_STARTS[name]
            instruction = list(INSTRUCTION.finditer(body))[(pc - int(name[4:], 16)) // 4]
            if instruction[1].strip() != expected:
                raise ValueError('logic-rate snapshot entry changed: ' + name)
            body = body[:instruction.start()] + capture + body[instruction.start():]
        else:
            body = prologue + capture + body[len(prologue):]
        body = body.replace('core::logic_rate()', 'logic_rate_state.rate')
        body = body.replace('core::logic_rate_aligned()', 'logic_rate_state.aligned')
        body = body.replace('core::logic_rate_playback_step()', 'logic_rate_state.playback_step()')
    return body
