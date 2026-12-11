// [UIT 0510] The places in TotK 1.4.3's main the direct mouse camera hooks (mouse_direct.c). One list for both sides:
// tools/lifter/patches.py reads the MD_HOOK / MD_SITE lines below (main offset, the instruction word it must find
// there) and mouse_direct.c includes the same lines for what each one does. Found by totk-pc-recomp's direct mouse
// mode (MIT); the words are checked against the game when it is translated, all or none.
//
// MD_HOOK(offset, word, function): the call comes before the instruction, which then runs unchanged.
// MD_SITE(offset, word, mode, axis, role, input register, flags): a camera mode's float load; the call comes after
// the load and may change the register it loaded.
//   ROLE_STICK  the load of the processed stick the mode turns by (input +0x420 x / +0x424 y, input object in the
//               register named): the stick has only the controller in it already; it leaves this step's mouse degrees
//               for the base load of the same axis, and marks the step as one the direct path reaches
//   ROLE_BASE   the load of the angle the turn is added to: the degrees are added (ROLE_BASE_KEEP: and kept for the
//               next base load, where the game loads the same turn twice)
//   ROLE_TEST   a load that only tests for input: a moving mouse with the controller at rest reads as a tiny push
// Flags: MD_EPS (a stick load that is also the input test), MD_LIMIT (the pitch at object +0x160 stays inside
// +0x1ac..+0x1b0), MD_NOT_OFFSET (Recall's cursor, input +0x15c bit 8, is left to the right stick).
// Left out for now: Recall's cursor (the ability camera's offset mode), ClimbObj (its pitch load writes its base
// register back) and the cameras that map the stick to a position (HorseLockOnEmpty); those go through the stick.

MD_HOOK(0x874cb4, 0xbd042289, uit_md_camera_input)      // str s9, [x20, #0x420]: camera input, the processed stick
MD_HOOK(0x874d7c, 0x6d40a3e9, uit_md_camera_activity)   // ldp d9, d8, [sp, #8]: its activity flags in w8
MD_HOOK(0x18e444, 0xf9400408, uit_md_orbit_begin)       // ldr x8, [x0, #8]: free camera begin
MD_HOOK(0x18ea34, 0xb9418a88, uit_md_orbit_state)       // ldr w8, [x20, #0x188]: free camera state choice (w10)
MD_HOOK(0x18f108, 0xbd4047ec, uit_md_orbit_angles)      // ldr s12, [sp, #0x44]: free camera final angles
MD_HOOK(0x1d59460, 0xb9004be8, uit_md_hand_input)       // str w8, [sp, #0x48]: Ultrahand, after its curves

// Aiming (bow, throwing): yaw [x29-0x48], pitch target +0x15c
MD_SITE(0x23beb94, 0xbd4426c1, MD_AIM, 1, ROLE_STICK, 22, 0)              // ldr s1, [x22, #0x424]
MD_SITE(0x23bebc8, 0xbd415e61, MD_AIM, 1, ROLE_BASE, 0, 0)                // ldr s1, [x19, #0x15c]
MD_SITE(0x23bee2c, 0xbd4422c1, MD_AIM, 0, ROLE_STICK, 22, 0)              // ldr s1, [x22, #0x420]
MD_SITE(0x23beeec, 0xbc5b83a1, MD_AIM, 0, ROLE_BASE, 0, 0)                // ldur s1, [x29, #-0x48]
// AimingTelescope (the scope)
MD_SITE(0x23c0a10, 0xbd4422e0, MD_SCOPE, 0, ROLE_STICK, 23, 0)            // ldr s0, [x23, #0x420]
MD_SITE(0x23c0a1c, 0xbd4426eb, MD_SCOPE, 1, ROLE_STICK, 23, MD_LIMIT)     // ldr s11, [x23, #0x424]
MD_SITE(0x23c0b00, 0xbd416260, MD_SCOPE, 1, ROLE_BASE, 0, 0)              // ldr s0, [x19, #0x160]
MD_SITE(0x23c0e80, 0xbd405be1, MD_SCOPE, 0, ROLE_BASE, 0, 0)              // ldr s1, [sp, #0x58]
// SpecialPower (the abilities)
MD_SITE(0x23d2eec, 0xbd4422e8, MD_ABILITY, 0, ROLE_STICK, 23, MD_NOT_OFFSET)              // ldr s8, [x23, #0x420]
MD_SITE(0x23d2ef4, 0xbd4426ee, MD_ABILITY, 1, ROLE_STICK, 23, MD_NOT_OFFSET | MD_LIMIT)   // ldr s14, [x23, #0x424]
MD_SITE(0x23d3158, 0xbd416260, MD_ABILITY, 1, ROLE_BASE, 0, 0)            // ldr s0, [x19, #0x160]
MD_SITE(0x23d34cc, 0xbc5b03a1, MD_ABILITY, 0, ROLE_BASE, 0, 0)            // ldur s1, [x29, #-0x50]
// Horse
MD_SITE(0x23cb274, 0xbd442288, MD_HORSE, 0, ROLE_STICK, 20, 0)            // ldr s8, [x20, #0x420]
MD_SITE(0x23cb2a0, 0xbd406a61, MD_HORSE, 0, ROLE_BASE, 0, 0)              // ldr s1, [x19, #0x68]
MD_SITE(0x23cb3f8, 0xbd4426a8, MD_HORSE, 1, ROLE_STICK, 21, 0)            // ldr s8, [x21, #0x424]
MD_SITE(0x23cb424, 0xbd406661, MD_HORSE, 1, ROLE_BASE, 0, 0)              // ldr s1, [x19, #0x64]
// CameraFinder (the Purah Pad camera)
MD_SITE(0x23c2890, 0xbd4426ad, MD_FINDER, 1, ROLE_STICK, 21, 0)           // ldr s13, [x21, #0x424]
MD_SITE(0x23c28b4, 0xbd405261, MD_FINDER, 1, ROLE_BASE, 0, 0)             // ldr s1, [x19, #0x50]
MD_SITE(0x23c2934, 0xbd4422ad, MD_FINDER, 0, ROLE_STICK, 21, 0)           // ldr s13, [x21, #0x420]
MD_SITE(0x23c2964, 0xbd404be1, MD_FINDER, 0, ROLE_BASE, 0, 0)             // ldr s1, [sp, #0x48]
// Wakeboard (Zonai devices you ride)
MD_SITE(0x23da694, 0xbd4422c1, MD_WAKEBOARD, 0, ROLE_STICK, 22, MD_EPS)   // ldr s1, [x22, #0x420]
MD_SITE(0x23da698, 0xbd4426c0, MD_WAKEBOARD, 1, ROLE_STICK, 22, 0)        // ldr s0, [x22, #0x424]
MD_SITE(0x23da840, 0xbd40da60, MD_WAKEBOARD, 1, ROLE_BASE, 0, 0)          // ldr s0, [x19, #0xd8] (pitch)
MD_SITE(0x23daed8, 0xbd403fe9, MD_WAKEBOARD, 0, ROLE_BASE, 0, 0)          // ldr s9, [sp, #0x3c] (yaw)
// ShieldSurfing
MD_SITE(0x23d0100, 0xbd4422c1, MD_SHIELD, 0, ROLE_STICK, 22, MD_EPS)      // ldr s1, [x22, #0x420]
MD_SITE(0x23d0104, 0xbd4426c0, MD_SHIELD, 1, ROLE_STICK, 22, 0)           // ldr s0, [x22, #0x424]
MD_SITE(0x23d02ac, 0xbd40de60, MD_SHIELD, 1, ROLE_BASE, 0, 0)             // ldr s0, [x19, #0xdc] (pitch)
MD_SITE(0x23d087c, 0xbd403fe9, MD_SHIELD, 0, ROLE_BASE, 0, 0)             // ldr s9, [sp, #0x3c] (yaw)
// WaterfallClimb (its vertical axis moves the camera's height and stays the stick's)
MD_SITE(0x23dced8, 0xbd4422cd, MD_WATERFALL, 0, ROLE_STICK, 22, 0)        // ldr s13, [x22, #0x420]
MD_SITE(0x23dd070, 0xb85cc3a8, MD_WATERFALL, 0, ROLE_BASE, 0, 0)          // ldur w8, [x29, #-0x34] (yaw, as bits)
// Tail (wall climbing)
MD_SITE(0x23d4b14, 0xbd44228c, MD_TAIL, 0, ROLE_STICK, 20, 0)             // ldr s12, [x20, #0x420]
MD_SITE(0x23d4b1c, 0xbd44268d, MD_TAIL, 1, ROLE_STICK, 20, 0)             // ldr s13, [x20, #0x424]
MD_SITE(0x23d4f34, 0xbd40c260, MD_TAIL, 0, ROLE_BASE, 0, 0)               // ldr s0, [x19, #0xc0] (yaw)
MD_SITE(0x23d5028, 0xbd40b661, MD_TAIL, 1, ROLE_BASE, 0, 0)               // ldr s1, [x19, #0xb4] (pitch)
// LockOn / Target: the step's turn is loaded twice
MD_SITE(0x23d756c, 0xbd442300, MD_LOCKON, 0, ROLE_TEST, 24, 0)            // ldr s0, [x24, #0x420] (the input test)
MD_SITE(0x23d7594, 0xbd442301, MD_LOCKON, 0, ROLE_STICK, 24, 0)           // ldr s1, [x24, #0x420]
MD_SITE(0x23d75b4, 0xbd4023e0, MD_LOCKON, 0, ROLE_BASE_KEEP, 0, 0)        // ldr s0, [sp, #0x20] (the yaw turn)
MD_SITE(0x23d75c4, 0xbd4023e9, MD_LOCKON, 0, ROLE_BASE, 0, 0)             // ldr s9, [sp, #0x20]
MD_SITE(0x23d7998, 0xbd442701, MD_LOCKON, 1, ROLE_STICK, 24, 0)           // ldr s1, [x24, #0x424]
MD_SITE(0x23d79b8, 0xbd4023e0, MD_LOCKON, 1, ROLE_BASE_KEEP, 0, 0)        // ldr s0, [sp, #0x20] (the pitch turn)
MD_SITE(0x23d79c8, 0xbd4023ea, MD_LOCKON, 1, ROLE_BASE, 0, 0)             // ldr s10, [sp, #0x20]
// LockOnAimingAt (the bow drawn while locked on)
MD_SITE(0x23cecb4, 0xbd4426a9, MD_LOCKON_AIM, 1, ROLE_STICK, 21, 0)       // ldr s9, [x21, #0x424]
MD_SITE(0x23cecf8, 0xbd419a61, MD_LOCKON_AIM, 1, ROLE_BASE, 0, 0)         // ldr s1, [x19, #0x198] (pitch offset)
MD_SITE(0x23ced0c, 0xbd4422a9, MD_LOCKON_AIM, 0, ROLE_STICK, 21, 0)       // ldr s9, [x21, #0x420]
MD_SITE(0x23ced4c, 0xbd419e61, MD_LOCKON_AIM, 0, ROLE_BASE, 0, 0)         // ldr s1, [x19, #0x19c] (yaw offset)
// EventMultiTalk and EventTalkManual (conversations you can look around in)
MD_SITE(0x23c542c, 0xbd4426eb, MD_TALK, 1, ROLE_STICK, 23, 0)             // ldr s11, [x23, #0x424]
MD_SITE(0x23c546c, 0xbd405e61, MD_TALK, 1, ROLE_BASE, 0, 0)               // ldr s1, [x19, #0x5c] (pitch)
MD_SITE(0x23c54d4, 0xbd4422eb, MD_TALK, 0, ROLE_STICK, 23, MD_EPS)        // ldr s11, [x23, #0x420] (also the test)
MD_SITE(0x23c5554, 0xbd406661, MD_TALK, 0, ROLE_BASE, 0, 0)               // ldr s1, [x19, #0x64] (yaw)
MD_SITE(0x23c90ac, 0xbd442709, MD_TALK_MANUAL, 1, ROLE_STICK, 24, 0)      // ldr s9, [x24, #0x424]
MD_SITE(0x23c90d8, 0xbd407661, MD_TALK_MANUAL, 1, ROLE_BASE, 0, 0)        // ldr s1, [x19, #0x74] (pitch)
MD_SITE(0x23c9140, 0xbd442309, MD_TALK_MANUAL, 0, ROLE_STICK, 24, 0)      // ldr s9, [x24, #0x420]
MD_SITE(0x23c9170, 0xbd407e61, MD_TALK_MANUAL, 0, ROLE_BASE, 0, 0)        // ldr s1, [x19, #0x7c] (yaw)
