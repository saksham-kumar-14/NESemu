#!/usr/bin/env bash
set -euo pipefail

RUNNER="$1"
CACHE="${2:-build/test-roms}"

# downloads from `christopherpow/nes-test-roms` repo
COMMIT="95d8f621ae55cee0d09b91519a8989ae0e64753b"
URL="https://github.com/christopherpow/nes-test-roms/archive/${COMMIT}.tar.gz"
SHA256="78aab1d5e5d1fb717fd4200c0525ec08a32e4c7e4094590cb6ace95a8ae81d7f"
ROOT="${CACHE}/nes-test-roms-${COMMIT}"

sha256() {
    if command -v sha256sum >/dev/null; then sha256sum "$1" | cut -d' ' -f1
    else shasum -a 256 "$1" | cut -d' ' -f1; fi
}

if [ ! -d "$ROOT" ]; then
    mkdir -p "$CACHE"
    echo "Downloading test ROMs (${COMMIT:0:8})..."
    curl -sSL -o "${CACHE}/roms.tar.gz" "$URL"
    if [ "$(sha256 "${CACHE}/roms.tar.gz")" != "$SHA256" ]; then
        echo "Checksum mismatch for downloaded test ROMs" >&2
        exit 1
    fi
    tar -xzf "${CACHE}/roms.tar.gz" -C "$CACHE"
    rm "${CACHE}/roms.tar.gz"
fi

# ROMs that report through the $6000 protocol
PROTOCOL_ROMS=(
    instr_test-v5/rom_singles/01-basics.nes
    instr_test-v5/rom_singles/02-implied.nes
    instr_test-v5/rom_singles/03-immediate.nes
    instr_test-v5/rom_singles/04-zero_page.nes
    instr_test-v5/rom_singles/05-zp_xy.nes
    instr_test-v5/rom_singles/06-absolute.nes
    instr_test-v5/rom_singles/07-abs_xy.nes
    instr_test-v5/rom_singles/08-ind_x.nes
    instr_test-v5/rom_singles/09-ind_y.nes
    instr_test-v5/rom_singles/10-branches.nes
    instr_test-v5/rom_singles/11-stack.nes
    instr_test-v5/rom_singles/12-jmp_jsr.nes
    instr_test-v5/rom_singles/13-rts.nes
    instr_test-v5/rom_singles/14-rti.nes
    instr_test-v5/rom_singles/15-brk.nes
    instr_test-v5/rom_singles/16-special.nes
    instr_misc/rom_singles/01-abs_x_wrap.nes
    instr_misc/rom_singles/02-branch_wrap.nes
    instr_misc/rom_singles/03-dummy_reads.nes
    cpu_dummy_writes/cpu_dummy_writes_oam.nes
    cpu_dummy_writes/cpu_dummy_writes_ppumem.nes
    cpu_exec_space/test_cpu_exec_space_ppuio.nes
    cpu_exec_space/test_cpu_exec_space_apu.nes
    cpu_interrupts_v2/rom_singles/2-nmi_and_brk.nes
    ppu_vbl_nmi/rom_singles/01-vbl_basics.nes
    ppu_vbl_nmi/rom_singles/02-vbl_set_time.nes
    ppu_vbl_nmi/rom_singles/03-vbl_clear_time.nes
    ppu_vbl_nmi/rom_singles/04-nmi_control.nes
    ppu_vbl_nmi/rom_singles/05-nmi_timing.nes
    ppu_vbl_nmi/rom_singles/06-suppression.nes
    ppu_vbl_nmi/rom_singles/07-nmi_on_timing.nes
    ppu_vbl_nmi/rom_singles/08-nmi_off_timing.nes
    ppu_vbl_nmi/rom_singles/09-even_odd_frames.nes
    ppu_vbl_nmi/rom_singles/10-even_odd_timing.nes
    ppu_open_bus/ppu_open_bus.nes
    ppu_read_buffer/test_ppu_read_buffer.nes
    oam_read/oam_read.nes
    oam_stress/oam_stress.nes
    # MMC1 (mapper 1): multi-test builds that bank-switch between sub-tests
    instr_test-v5/all_instrs.nes
    instr_test-v5/official_only.nes
    ppu_vbl_nmi/ppu_vbl_nmi.nes
    # MMC3 (mapper 4)
    mmc3_test_2/rom_singles/1-clocking.nes
    mmc3_test_2/rom_singles/2-details.nes
    mmc3_test_2/rom_singles/3-A12_clocking.nes
    mmc3_test_2/rom_singles/4-scanline_timing.nes
    mmc3_test_2/rom_singles/5-MMC3.nes
)

# Older ROMs that only print their result on screen
SCREEN_ROMS=(
    cpu_dummy_reads/cpu_dummy_reads.nes
    sprite_overflow_tests/1.Basics.nes
    sprite_overflow_tests/2.Details.nes
    sprite_overflow_tests/3.Timing.nes
    sprite_overflow_tests/4.Obscure.nes
    sprite_overflow_tests/5.Emulator.nes
    mmc3_irq_tests/1.Clocking.nes
    mmc3_irq_tests/2.Details.nes
    mmc3_irq_tests/3.A12_clocking.nes
    mmc3_irq_tests/4.Scanline_timing.nes
    mmc3_irq_tests/6.MMC3_rev_B.nes
)

# Known failures, not run:
#   need the APU (Phase 5):
#     instr_timing/*                      APU length counter used as a timer
#     instr_misc/04-dummy_reads_apu       APU registers (also instr_misc.nes, which includes it)
#     cpu_interrupts_v2/1,3,4,5           APU frame IRQ
#   older MMC3A chip behaviour (we emulate MMC3B/C, what nearly every game shipped with):
#     mmc3_test_2/6-MMC3_alt, mmc3_irq_tests/5.MMC3_rev_A

passed=0
failed=()

run() {
    local mode="$1" rom="$2" seconds="$3"
    local args=()
    [ "$mode" = screen ] && args+=(--screen)
    if "$RUNNER" "${args[@]}" "${ROOT}/${rom}" "$seconds" > /tmp/nes_testrom_out.$$ 2>&1; then
        printf "  PASS  %s\n" "$rom"
        passed=$((passed + 1))
    else
        printf "  FAIL  %s\n" "$rom"
        sed 's/^/        /' /tmp/nes_testrom_out.$$ | tail -8
        failed+=("$rom")
    fi
}

for rom in "${PROTOCOL_ROMS[@]}"; do run protocol "$rom" 120; done
for rom in "${SCREEN_ROMS[@]}";   do run screen   "$rom" 15; done
rm -f /tmp/nes_testrom_out.$$

total=$((${#PROTOCOL_ROMS[@]} + ${#SCREEN_ROMS[@]}))
echo
echo "Test ROMs: ${passed}/${total} passed"
if [ ${#failed[@]} -gt 0 ]; then
    exit 1
fi
