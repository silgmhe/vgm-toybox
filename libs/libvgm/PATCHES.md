# Local patches to libvgm

`docs/desgin/maintenance-policy.md` §2 requires every local change to this vendored tree to be
listed here, because a sync with upstream silently reverts anything that is not written down.

Baseline: upstream `libvgm` as vendored on 2026-10-17 (see the policy's §2 for what was removed at
that time). Everything below was added after that baseline.

## 1. `emu/cores/ymf271.c` — 48 channels and a per-slot mute

**Added by** `682894c` (feat(ymf271): a row is a slot) and `2cd20c4` (perf: skip a fully muted
group).

| What | Where |
|---|---|
| `DeviceChannels()` returns 48 instead of 12 | `DeviceChannels`, near `:100` |
| `YMF271Chip::SlotMute` (64 bits, one per slot) | `YMF271Chip`, after `groups[12]` |
| `ymf271_set_slot_mute()` via the new `DEVRW_SLOTMUTE` rwType | before `ymf271_set_log_cb` |
| `slot_muted()` / `slot_mix_attenuation()`; every mix term goes through the latter | after `calculate_slot_volume` |
| `update_pcm` zeroes its four channel volumes for a muted slot | `update_pcm` |
| a group whose four slots are all muted is skipped before the algorithm switch | top of the group loop in `ymf271_update` |
| `chip->SlotMute = 0` in `device_start_ymf271` | `device_start_ymf271` |

**Why.** The chip is twelve groups of four slots, and a group is a *voice* only in sync 0: sync 1
is two voices, sync 3 is four samples, and a listener hears those separately. The existing
`SetMuteMask` carries 32 bits, one per group, so "solo the second sample of group 4" cannot be
expressed at all. The mute scales only the slot's contribution to the mix - `calculate_op` is
untouched - so a muted modulator still modulates its carrier (muting it changes the carrier's
loudness, not its timbre) and a muted sample keeps its position, resuming rather than restarting
when unmuted. The group skip is the same fact used as an optimisation: when all four slots are
muted the group's contribution is provably silence, which is what made one-player-per-row
affordable (3.75 → 0.85 ms per 512-sample block on `YMF271/01 Title Demo`).

**Upstream-ability.** Low. The 48-channel declaration is a host-facing contract, and MAME's core
does not model a slot-level mute either. Keep as a local patch; re-apply after each sync.

## 2. `emu/EmuStructs.h` — `DEVRW_SLOTMUTE`

**Added by** `682894c`.

```c
#define DEVRW_SLOTMUTE	0x82	// set slot mute mask, 64 bits
```

**Why.** `DEVRW_ALL` carries one `uint32_t`, and 48 slots need more. The constant is appended (the
next free value after `DEVRW_MEMSIZE`), so no existing rwType changes meaning.

**Upstream-ability.** This one is a reasonable upstream proposal on its own (a 64-bit channel mute
is useful to any device with more than 32 voices); it is bundled with patch 1 in practice.

## 3. `player/vgmplayer.cpp` — `RefreshMuting` reads both words for the YMF271

**Added by** `682894c`.

`VGMPlayer::RefreshMuting` gives the per-slot function `chnMute[0] | chnMute[1] << 32` for
`DEVID_YMF271`, instead of the usual "main device / linked device" reading of the two words.

**Why.** The two 32-bit words in `PLR_MUTE_OPTS` mean "the main device" and "the device linked
behind it". The YMF271 has no linked device, so the second word would never be delivered - and
slots 32-47 would be permanently unmutable. The special case is keyed on the device id and goes
through `SndEmu_GetDeviceFunc(..., RWF_CHN_MUTE | RWF_WRITE, DEVRW_SLOTMUTE, ...)`, so a build that
lacks patch 1 simply falls back to the group mask.

**Invariant.** This is only correct while the YMF271 has no linked device. If libvgm ever links one
behind it, the second word would be doing two jobs.

**Upstream-ability.** None in this form - it is a policy about one device's mute encoding. A
general "the device declares its own channel count > 32" mechanism would be the upstreamable
version, and would replace all three patches' host-facing parts at once.

## Re-applying after a sync

1. `git diff <upstream-base>..HEAD -- libs/libvgm` should show only the files above.
2. Re-check `DeviceChannels` still returns 48 and `slot_mix_attenuation` is still called by every
   mix term - a new upstream mix term added inside `ymf271_update` would bypass the mute.
3. Run the OPX checks: `vgm_chip_test` (slot-level patch/audible cases), `vgm_mixer_test` on
   `test_file/YMF271/01 Title Demo.vgz --tracks` (full mix rms 0.09625, row `1-1` 0.03271),
   and `ctest -R engine.opx`.
