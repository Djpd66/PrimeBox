#!/bin/sh
# =============================================================================
# usb-watch.sh — Multi-slot storage hotplug & safe-eject watcher
#                for Denon Prime 4 (JC11) & Prime GO (JP11)
#
# Supports BOTH native Pioneer slots simultaneously:
#   Slot 1: /media/usb1/sda1 -> $CHROOT/media/usb1/sda1 -> /tmp/udev_usb1
#   Slot 2: /media/usb2/sda1 -> $CHROOT/media/usb2/sda1 -> /tmp/udev_usb2
#
# - Prime 4 (JC11, mode=all): watches internal SATA/USB drives (/dev/sd*),
#   external USB sticks (/dev/sd*), AND external SD card slot (/dev/mmcblk*
#   with device/type in SD|SDHC|SDXC or non-MMC removable=1), excluding eMMC/system mounts.
# - Prime GO (JP11, mode=rear): watches rear USB controllers (usb3/usb4).
# - Reuses existing EngineX automounts via bind-mount when already mounted
#   (avoids double-mount issues on exFAT/FAT32).
# - Checks ALL partitions on each drive (not just partition 1), preferring
#   Rekordbox-exported partitions (PIONEER/rekordbox/export.pdb).
# - Handles safe eject via /tmp/dualboot_eject_req (written by Prime 4's
#   physical Media Eject button via knobshim2.so) or `usb-watch.sh eject`.
#   Also updates /tmp/dualboot_usb_state for LED & slot status feedback.
#
# Usage:  sh /data/usb-watch.sh start|stop|status|run|eject [1|2|sd|all]|remount|cycle
# =============================================================================

if [ -n "${CHROOT_DIR:-}" ]; then
  CHROOT="$CHROOT_DIR"
elif [ "${DUALBOOT_MODEL:-rx3}" = "xz" ] || { [ -d /data/xz-run/lib ] && [ ! -d /data/rbx3-run/lib ]; }; then
  CHROOT="/data/xz-run"
else
  CHROOT="/data/rbx3-run"
fi

MNT1=/media/usb1/sda1
MNT2=/media/usb2/sda1
CH_MNT1="${CH_MNT1:-$CHROOT/media/usb1/sda1}"
CH_MNT2="${CH_MNT2:-$CHROOT/media/usb2/sda1}"
FIFO1=/tmp/udev_usb1
FIFO2=/tmp/udev_usb2
LOG=/data/usbwatch.log
PIDFILE=/tmp/usbwatch.pid
EJECT_REQ=/tmp/dualboot_eject_req
EJECTED_FILE=/tmp/dualboot_ejected
STATE_FILE=/tmp/dualboot_usb_state
EXTRA_MNT_BASE=/tmp/dualboot-extra
BUSES="${USBWATCH_BUSES:-3 4}"
POLL="${USBWATCH_POLL:-0.25}"
TIMEOUT_BIN=/data/timeout
ENG2RB_BIN="${ENG2RB_BIN:-}"
if [ -z "$ENG2RB_BIN" ]; then
  if [ -x /data/eng2rb ]; then
    ENG2RB_BIN=/data/eng2rb
  elif [ -x /data/enginex/rkb/assets/eng2rb ]; then
    ENG2RB_BIN=/data/enginex/rkb/assets/eng2rb
  fi
fi
DUALBOOTDENONENGINE_AUTO_ANALYZE="${DUALBOOTDENONENGINE_AUTO_ANALYZE:-1}"

log() { echo "$(date '+%F %T' 2>/dev/null || echo 'now') $$ $*" >> "$LOG"; }

detect_mode() {
  if [ -n "${USBWATCH_MODE:-}" ] && [ "$USBWATCH_MODE" != "auto" ]; then
    echo "$USBWATCH_MODE"
    return
  fi
  if [ "${USBWATCH_BUSES:-}" = "all" ]; then
    echo "all"
    return
  fi
  dev="${DUALBOOT_DEVICE:-}"
  if [ -z "$dev" ] && [ -r /sys/firmware/devicetree/base/inmusic,product-code ]; then
    dev=$(tr -d '\0\r\n' < /sys/firmware/devicetree/base/inmusic,product-code 2>/dev/null)
  fi
  case "$dev" in
    JC11|jc11|prime4|PRIME4) echo "all" ;;
    *) echo "rear" ;;
  esac
}

WATCH_MODE=$(detect_mode)

# Detect timeout syntax once (GNU `timeout 3 ...` vs BusyBox `timeout -t 3 ...`)
TIMEOUT_MODE="none"
if [ -x "$TIMEOUT_BIN" ]; then
  if "$TIMEOUT_BIN" 1 true >/dev/null 2>&1; then
    TIMEOUT_MODE="custom_gnu"
  elif "$TIMEOUT_BIN" -t 1 true >/dev/null 2>&1; then
    TIMEOUT_MODE="custom_bb"
  fi
elif command -v timeout >/dev/null 2>&1; then
  if timeout 1 true >/dev/null 2>&1; then
    TIMEOUT_MODE="gnu"
  elif timeout -t 1 true >/dev/null 2>&1; then
    TIMEOUT_MODE="bb"
  fi
fi

run_with_timeout() {
  secs=$1; shift
  case "$TIMEOUT_MODE" in
    custom_gnu) "$TIMEOUT_BIN" "$secs" "$@" ;;
    custom_bb)  "$TIMEOUT_BIN" -t "$secs" "$@" ;;
    gnu)        timeout "$secs" "$@" ;;
    bb)         timeout -t "$secs" "$@" ;;
    *)          "$@" ;;
  esac
}

slot_mnt() { [ "$1" = "2" ] && echo "$MNT2" || echo "$MNT1"; }
slot_ch_mnt() { [ "$1" = "2" ] && echo "$CH_MNT2" || echo "$CH_MNT1"; }
slot_fifo() { [ "$1" = "2" ] && echo "$FIFO2" || echo "$FIFO1"; }
slot_fifo_name() { [ "$1" = "2" ] && echo "udev_usb2" || echo "udev_usb1"; }

CACHED_RBP_PID=""

rbp_pid() {
  # Fast O(1) cache check before scanning all of /proc
  if [ -n "$CACHED_RBP_PID" ] && [ -r "/proc/$CACHED_RBP_PID/cmdline" ]; then
    if tr '\0' ' ' < "/proc/$CACHED_RBP_PID/cmdline" 2>/dev/null | grep -q '/root/pdj/rbp'; then
      echo "$CACHED_RBP_PID"
      return 0
    fi
  fi
  for p in /proc/[0-9]*; do
    [ -r "$p/cmdline" ] || continue
    if tr '\0' ' ' < "$p/cmdline" 2>/dev/null | grep -q '/root/pdj/rbp'; then
      CACHED_RBP_PID="${p#/proc/}"
      echo "$CACHED_RBP_PID"
      return 0
    fi
  done
  for p in /proc/[0-9]*; do
    if ls -l "$p/fd" 2>/dev/null | grep -qE 'udev_usb1|udev_usb2'; then
      CACHED_RBP_PID="${p#/proc/}"
      echo "$CACHED_RBP_PID"
      return 0
    fi
  done
  CACHED_RBP_PID=$(ps w 2>/dev/null | awk '/\/root\/pdj\/rbp/ && !/sh -c/ && !/strace/ && !/awk/ {print $1; exit}')
  [ -n "$CACHED_RBP_PID" ] && echo "$CACHED_RBP_PID"
}

fifo_is_open_by_rbp() {
  fname=$1
  rp=$(rbp_pid)
  if [ -n "$rp" ] && ls -l "/proc/$rp/fd" 2>/dev/null | grep -q "$fname"; then
    return 0
  fi
  for p in /proc/[0-9]*; do
    if ls -l "$p/fd" 2>/dev/null | grep -q "$fname"; then
      return 0
    fi
  done
  return 1
}

# Check whether any partition of $1 is a core OS mount (/, /data, /boot, /usr, /var)
is_system_disk() {
  d=$1
  awk -v d="$d" '$2 ~ /^(\/|\/data|\/boot|\/usr|\/var)$/ && $1 ~ ("^/dev/" d "([^0-9]|$)") { found=1 } END { exit !found }' /proc/mounts 2>/dev/null
}

# Check whether block device $1 is an external SD/SDHC/SDXC card slot (/dev/mmcblk*)
is_sd_card() {
  d=$1
  case "$d" in
    mmcblk*) : ;;
    *) return 1 ;;
  esac
  case "$d" in
    *boot*|*rpmb*) return 1 ;;
  esac
  [ -e "/sys/block/$d" ] || return 1
  is_system_disk "$d" && return 1
  dtype=$(tr -d '\0\r\n ' < "/sys/block/$d/device/type" 2>/dev/null | tr 'a-z' 'A-Z' || true)
  case "$dtype" in
    SD|SDHC|SDXC) return 0 ;;
    MMC) return 1 ;;
  esac
  if [ -r "/sys/block/$d/removable" ]; then
    rmv=$(tr -d ' \t\r\n' < "/sys/block/$d/removable" 2>/dev/null || true)
    [ "$rmv" = "1" ] && return 0
  fi
  return 1
}

# Check whether block device $1 is an internal/fixed drive (Prime 4 2.5" SATA bay)
# that must NOT be unmounted by the physical EJECT button.
INTERNAL_LIST=/data/dualboot_internal_disks
is_internal_drive() {
  d=$1
  [ -n "$d" ] || return 1

  # Explicit user pin list (block name or model/serial substring, one per line)
  if [ -r "$INTERNAL_LIST" ]; then
    mdl=$(tr -d '\0\r\n' < "/sys/block/$d/device/model" 2>/dev/null || true)
    ser=$(tr -d '\0\r\n' < "/sys/block/$d/device/serial" 2>/dev/null || true)
    while IFS= read -r entry; do
      case "$entry" in ''|\#*) continue ;; esac
      [ "$entry" = "$d" ] && return 0
      case "$mdl" in *"$entry"*) return 0 ;; esac
      case "$ser" in *"$entry"*) return 0 ;; esac
    done < "$INTERNAL_LIST"
  fi

  # External SD cards on Prime 4 are always removable even if a kernel reports removable=0
  if is_sd_card "$d"; then
    return 1
  fi

  tgt=$(readlink "/sys/block/$d" 2>/dev/null || true)
  case "$tgt" in
    *"/ata"*|*"/ahci"*|*"/sata"*) return 0 ;;
  esac

  # On Linux, USB flash drives & SD cards report removable=1;
  # internal SATA drives (and fixed bridges) report removable=0.
  if [ -r "/sys/block/$d/removable" ]; then
    rmv=$(tr -d ' \t\r\n' < "/sys/block/$d/removable" 2>/dev/null || true)
    if [ "$rmv" = "0" ]; then
      return 0
    fi
  fi
  return 1
}

# List all candidate external storage block devices (one per line)
list_storage_devs() {
  if [ "$WATCH_MODE" = "rear" ]; then
    for blk in /sys/block/sd*; do
      [ -e "$blk" ] || continue
      tgt=$(readlink "$blk" 2>/dev/null) || continue
      for b in $BUSES; do
        case "$tgt" in
          *"/usb$b/"*) echo "${blk##*/}"; break ;;
        esac
      done
    done
    return 0
  fi

  # Prime 4 / all mode: all non-system /dev/sd* (USB + internal SATA-USB bay)
  for blk in /sys/block/sd*; do
    [ -e "$blk" ] || continue
    bname=${blk##*/}
    is_system_disk "$bname" && continue
    echo "$bname"
  done

  # External SD/SDHC/SDXC card slot(s) (/dev/mmcblk*, excluding eMMC/boot/rpmb/system)
  for blk in /sys/block/mmcblk*; do
    [ -e "$blk" ] || continue
    bname=${blk##*/}
    if is_sd_card "$bname"; then
      echo "$bname"
    fi
  done
}

# Return the first non-usb1/usb2 host mountpoint for /dev/$part (decoded \040 -> space), if any
existing_mount_of() {
  part=$1
  awk -v dev="/dev/$part" '
    $1 == dev && $2 !~ /^\/media\/usb[12](\/|$)/ && $2 !~ /^\/tmp\/dualboot-extra(\/|$)/ && $2 !~ /rbx3-run|xz-run/ {
      gsub(/\\040/, " ", $2);
      gsub(/\\011/, "\t", $2);
      print $2;
      exit
    }
  ' /proc/mounts 2>/dev/null
}

# Wait briefly and select the best data partition on $dev
# Prefers partitions with PIONEER/rekordbox/export.pdb, skips tiny EFI/MSR partitions (<32MB).
find_partition() {
  dev=$1
  sep=""
  case "$dev" in
    mmcblk*|nvme*) sep="p" ;;
  esac

  # Wait up to 2s for at least one partition node to appear (if partitioned)
  i=0
  while [ $i -lt 20 ]; do
    found_any=0
    for p in /sys/block/"$dev"/"${dev}${sep}"*; do
      [ -d "$p" ] && found_any=1 && break
    done
    [ "$found_any" -eq 1 ] && break
    i=$((i + 1))
    sleep 0.1
  done

  best_part=""
  best_size=0
  rb_part=""

  for pdir in /sys/block/"$dev"/"${dev}${sep}"*; do
    [ -d "$pdir" ] || continue
    pname=${pdir##*/}
    [ -b "/dev/$pname" ] || continue
    sz=$(cat "$pdir/size" 2>/dev/null || echo 0)
    # Use awk for sector math: 4TB GPT = ~7.8e9 sectors, which overflows 32-bit ash ints
    case "$sz" in ''|*[!0-9]*) sz=0 ;; esac
    if awk -v s="$sz" 'BEGIN { exit !(s+0 < 65536) }'; then
      continue
    fi
    em=$(existing_mount_of "$pname")
    if [ -n "$em" ] && [ -f "$em/PIONEER/rekordbox/export.pdb" ]; then
      rb_part="$pname"
      break
    fi
    if awk -v s="$sz" -v b="$best_size" 'BEGIN { exit !(s+0 > b+0) }'; then
      best_size="$sz"
      best_part="$pname"
    fi
  done

  if [ -n "$rb_part" ]; then
    echo "$rb_part"
    return 0
  fi
  if [ -n "$best_part" ]; then
    echo "$best_part"
    return 0
  fi

  # Whole-disk filesystem fallback
  if [ -b "/dev/$dev" ] && blkid "/dev/$dev" >/dev/null 2>&1; then
    echo "$dev"
    return 0
  fi
  return 1
}

# Check if a block device already has a known Rekordbox export on an existing EngineX mount
has_rekordbox_hint() {
  dev=$1
  sep=""
  case "$dev" in mmcblk*|nvme*) sep="p" ;; esac
  for pdir in /sys/block/"$dev"/"${dev}${sep}"*; do
    [ -d "$pdir" ] || continue
    pname=${pdir##*/}
    em=$(existing_mount_of "$pname")
    if [ -n "$em" ] && [ -f "$em/PIONEER/rekordbox/export.pdb" ]; then
      return 0
    fi
  done
  em=$(existing_mount_of "$dev")
  [ -n "$em" ] && [ -f "$em/PIONEER/rekordbox/export.pdb" ] && return 0
  return 1
}

is_ejected() {
  dev=$1
  [ -f "$EJECTED_FILE" ] || return 1
  grep -qx "$dev" "$EJECTED_FILE" 2>/dev/null
}

mark_ejected() {
  dev=$1
  touch "$EJECTED_FILE"
  if ! grep -qx "$dev" "$EJECTED_FILE" 2>/dev/null; then
    echo "$dev" >> "$EJECTED_FILE"
  fi
}

clear_ejected() {
  dev=$1
  [ -f "$EJECTED_FILE" ] || return 0
  tmp="$EJECTED_FILE.tmp.$$"
  grep -vx "$dev" "$EJECTED_FILE" > "$tmp" 2>/dev/null || : > "$tmp"
  mv -f "$tmp" "$EJECTED_FILE"
}

# Keep only still-connected devices in /tmp/dualboot_ejected so re-plugging auto-mounts!
prune_ejected() {
  [ -f "$EJECTED_FILE" ] || return 0
  present="$1"
  tmp="$EJECTED_FILE.tmp.$$"
  : > "$tmp"
  while IFS= read -r d; do
    [ -n "$d" ] || continue
    case " $present " in
      *" $d "*) echo "$d" >> "$tmp" ;;
    esac
  done < "$EJECTED_FILE"
  mv -f "$tmp" "$EJECTED_FILE"
}

# --- tell rbp about a storage event (FIFO; rbp keeps it open O_RDWR) --------
notify_slot() {
  slot=$1
  msg=$2
  fifo=$(slot_fifo "$slot")
  fname=$(slot_fifo_name "$slot")

  if [ ! -p "$fifo" ]; then
    log "notify[usb$slot]: $fifo missing (rbp down?)"
    return 1
  fi

  if ! fifo_is_open_by_rbp "$fname"; then
    log "notify[usb$slot]: $fname not open by rbp yet — will retry"
    return 1
  fi

  if run_with_timeout 3 sh -c 'printf "%s" "$1" > "$2"' sh "$msg" "$fifo" 2>/dev/null; then
    log "notify[usb$slot]: $msg"
    return 0
  fi

  # Direct fallback when FIFO is confirmed open O_RDWR by rbp and timeout binary differs
  if printf "%s" "$msg" > "$fifo" 2>/dev/null; then
    log "notify[usb$slot]: $msg (direct)"
    return 0
  fi

  log "notify[usb$slot]: FAILED '$msg' (timeout_mode=$TIMEOUT_MODE)"
  return 1
}

is_mount_ro() {
  _mp=$1
  awk -v mp="$_mp" '
    {
      p=$2; gsub(/\\040/, " ", p); gsub(/\\011/, "\t", p);
      if (p == mp) {
        if ($4 ~ /(^|,)ro(,|$)/) found=1;
        else found=0;
      }
    }
    END { exit !(found == 1) }
  ' /proc/mounts 2>/dev/null
}

enforce_ro_bind() {
  _mp=$1
  _tag=$2
  if ! is_mount_ro "$_mp"; then
    mount -o remount,ro,bind "$_mp" 2>/dev/null || mount -o remount,ro "$_mp" 2>/dev/null || true
  fi
  if is_mount_ro "$_mp"; then
    log "ro-guard[$_tag]: verified READ-ONLY ($_mp) — Engine DJ library write-protected"
    return 0
  fi
  log "ro-guard[$_tag]: WARNING could not confirm ro flag on $_mp"
  return 1
}

mount_part_with_fallback() {
  part=$1
  mnt=$2

  # Reuse EngineX's existing mountpoint via strictly READ-ONLY bind-mount when available.
  # Per-bind MS_RDONLY protects physical drives & Engine Library/Database2/m.db from
  # any writes by XDJ-RX3/XDJ-XZ rbp while leaving EngineX's host mount untouched.
  existing=$(existing_mount_of "$part")
  if [ -n "$existing" ] && mountpoint -q "$existing" 2>/dev/null; then
    if mount --bind "$existing" "$mnt" 2>/dev/null; then
      enforce_ro_bind "$mnt" "$part" || true
      log "attach: bind-reused EngineX mount '$existing' (/dev/$part) READ-ONLY -> $mnt"
      return 0
    fi
  fi

  fstype=$(blkid -s TYPE -o value "/dev/$part" 2>/dev/null)
  [ -n "$fstype" ] || fstype=vfat

  # ALWAYS mount physical drives READ-ONLY (ro) so Pioneer rbp can NEVER corrupt Engine DJ m.db
  case "$fstype" in
    vfat|msdos)
      mount -t vfat -o ro,noatime,shortname=mixed,dmask=022,fmask=133,codepage=437,iocharset=iso8859-1,utf8 "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (vfat ro full) -> $mnt"; return 0; }
      mount -t vfat -o ro,noatime,shortname=mixed,utf8 "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (vfat ro utf8) -> $mnt"; return 0; }
      mount -t vfat -o ro,noatime,shortname=mixed "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (vfat ro basic) -> $mnt"; return 0; }
      mount -t vfat -o ro,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (vfat ro minimal) -> $mnt"; return 0; }
      ;;
    exfat)
      mount -t exfat -o ro,noatime,iocharset=utf8 "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (exfat ro utf8) -> $mnt"; return 0; }
      mount -t exfat -o ro,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (exfat ro) -> $mnt"; return 0; }
      ;;
    hfsplus)
      mount -t hfsplus -o ro,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (hfsplus ro) -> $mnt"; return 0; }
      ;;
    ntfs|ntfs3)
      mount -t ntfs3 -o ro,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (ntfs3 ro) -> $mnt"; return 0; }
      mount -o ro,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (ntfs ro) -> $mnt"; return 0; }
      ;;
    *)
      mount -o ro,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part ($fstype ro) -> $mnt"; return 0; }
      mount -o ro "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part ($fstype ro minimal) -> $mnt"; return 0; }
      ;;
  esac

  log "attach: FAILED to mount /dev/$part ro (fstype=$fstype) -> $mnt"
  return 1
}

attach_slot() {
  slot=$1
  dev=$2
  mnt=$(slot_mnt "$slot")
  ch_mnt=$(slot_ch_mnt "$slot")

  part=$(find_partition "$dev") || { log "attach[usb$slot]: no usable partition on $dev"; return 1; }

  mkdir -p "$mnt"
  was_mounted=0
  if mountpoint -q "$mnt" 2>/dev/null; then
    was_mounted=1
    log "attach[usb$slot]: $mnt already mounted (refreshing bind)"
  else
    mount_part_with_fallback "$part" "$mnt" || return 1
  fi

  mkdir -p "$ch_mnt"
  if ! mountpoint -q "$ch_mnt" 2>/dev/null; then
    if ! bind_ro "$mnt" "$ch_mnt"; then
      log "attach[usb$slot]: chroot ro-bind $mnt -> $ch_mnt failed"
      return 1
    fi
    enforce_ro_bind "$ch_mnt" "usb$slot-chroot" || true
    log "attach[usb$slot]: chroot ro-bind ok ($ch_mnt)"
  else
    enforce_ro_bind "$ch_mnt" "usb$slot-chroot" || true
  fi
  if has_engine_mdb "$mnt"; then
    log "ro-guard[usb$slot]: Engine DJ library detected on $dev — strictly read-only (zero writes possible)"
  fi

  # Attach immediately without blocking usb2; async Phase 1 scheduler runs right after
  # both drives are mounted and notified to rbp.

  # Fast path: skip redundant umount+wait on clean first attach
  if [ "$was_mounted" -eq 1 ]; then
    if notify_slot "$slot" "umount $mnt"; then
      sleep 0.1
      notify_slot "$slot" "mount $mnt" && return 0
    fi
  else
    if notify_slot "$slot" "mount $mnt"; then
      return 0
    fi
  fi
  # Return 2 = mounted ok, notify pending retry
  return 2
}

# --- gig-safe zero-write shadow eng2rb analyzer (Engine m.db + loose files + RB merge) ---
eng2rb_pid_file() { echo "/tmp/eng2rb.usb$1.pid"; }
eng2rb_rc_file()  { echo "/tmp/eng2rb.usb$1.rc"; }
eng2rb_shadow_base() {
  slot=$1
  # Prefer tmpfs (/tmp) if >= 256 MB free; fallback to /data/eng2rb-shadow (never writes to USB/SD!)
  tmp_kb=$(df -Pk /tmp 2>/dev/null | awk 'NR==2 {print $4}')
  case "$tmp_kb" in ''|*[!0-9]*) tmp_kb=0 ;; esac
  if [ "$tmp_kb" -ge 262144 ]; then
    echo "/tmp/eng2rb-shadow/usb$slot"
  else
    echo "/data/eng2rb-shadow/usb$slot"
  fi
}

eng2rb_shadow_dir_file() { echo "/tmp/eng2rb.usb$1.shadow"; }
eng2rb_phase_file()      { echo "/tmp/eng2rb.usb$1.phase"; }

has_engine_mdb() {
  _mnt=$1
  [ -d "$_mnt" ] || return 1
  if [ -f "$_mnt/Engine Library/Database2/m.db" ] || [ -f "$_mnt/Engine Library/m.db" ]; then
    return 0
  fi
  for _ed in "$_mnt"/*; do
    [ -d "$_ed" ] || continue
    case "${_ed##*/}" in
      [Ee][Nn][Gg][Ii][Nn][Ee]\ [Ll][Ii][Bb][Rr][Aa][Rr][Yy])
        [ -f "$_ed/m.db" ] && return 0
        for _d2 in "$_ed"/*; do
          [ -d "$_d2" ] || continue
          case "${_d2##*/}" in
            [Dd][Aa][Tt][Aa][Bb][Aa][Ss][Ee]2)
              for _mf in "$_d2"/*; do
                [ -f "$_mf" ] || continue
                case "${_mf##*/}" in
                  [Mm].[Dd][Bb]) return 0 ;;
                esac
              done
              ;;
          esac
        done
        ;;
    esac
  done
  return 1
}

eng2rb_slot_running() {
  _pf=$(eng2rb_pid_file "$1")
  [ -f "$_pf" ] || return 1
  _pid=$(cat "$_pf" 2>/dev/null || true)
  [ -n "$_pid" ] && kill -0 "$_pid" 2>/dev/null
}

eng2rb_any_running() {
  eng2rb_slot_running 1 && return 0
  eng2rb_slot_running 2 && return 0
  return 1
}

shadow_pdb_ready() {
  _sf=$(eng2rb_shadow_dir_file "$1")
  [ -f "$_sf" ] || return 1
  _sh=$(cat "$_sf" 2>/dev/null || true)
  [ -n "$_sh" ] && [ -f "$_sh/upper/PIONEER/rekordbox/export.pdb" ]
}

bind_ro() {
  mount --bind "$1" "$2" 2>/dev/null || return 1
  mount -o remount,ro,bind "$2" 2>/dev/null || true
  return 0
}

unmount_tree_under() {
  prefix=$1
  [ -n "$prefix" ] || return 0
  # Unmount nested mounts deepest-first so nothing stays busy
  awk -v p="$prefix" '$2 == p || index($2, p "/") == 1 { gsub(/\\040/, " ", $2); print $2 }' /proc/mounts 2>/dev/null \
    | sort -r | while IFS= read -r mp; do
      [ -n "$mp" ] || continue
      umount "$mp" 2>/dev/null || umount -l "$mp" 2>/dev/null || true
    done
}

cleanup_shadow_slot() {
  slot=$1
  sf=$(eng2rb_shadow_dir_file "$slot")
  shdir=""
  [ -f "$sf" ] && shdir=$(cat "$sf" 2>/dev/null || true)
  if [ -n "$shdir" ]; then
    unmount_tree_under "$shdir/view"
    rm -rf "$shdir" 2>/dev/null || true
  fi
  rm -f "$sf" 2>/dev/null || true
  # Clean any stale fixed shadow locations if left behind
  for base in "/tmp/eng2rb-shadow/usb$slot" "/data/eng2rb-shadow/usb$slot"; do
    if [ -d "$base" ]; then
      unmount_tree_under "$base/view"
      rm -rf "$base" 2>/dev/null || true
    fi
  done
}

kill_eng2rb_for_mount() {
  mnt=$1
  for p in /proc/[0-9]*; do
    pid=${p#/proc/}
    [ "$pid" = "$$" ] && continue
    [ -r "$p/cmdline" ] || continue
    cmd=$(tr '\0' ' ' < "$p/cmdline" 2>/dev/null || true)
    case "$cmd" in
      *"/eng2rb"*"$mnt"*|*"eng2rb $mnt"*)
        kill -TERM "$pid" 2>/dev/null || true
        ;;
    esac
  done
}

stop_eng2rb_for_slot() {
  slot=$1
  mnt=$(slot_mnt "$slot")
  pf=$(eng2rb_pid_file "$slot")
  rf=$(eng2rb_rc_file "$slot")
  kill_eng2rb_for_mount "$mnt"
  if [ -f "$pf" ]; then
    epid=$(cat "$pf" 2>/dev/null || true)
    if [ -n "$epid" ] && kill -0 "$epid" 2>/dev/null; then
      kill -TERM "$epid" 2>/dev/null || true
      i=0
      while [ $i -lt 10 ] && kill -0 "$epid" 2>/dev/null; do
        sleep 0.1
        i=$((i + 1))
      done
      kill -9 "$epid" 2>/dev/null || true
      log "eng2rb[usb$slot]: stopped wrapper pid=$epid"
    fi
  fi
  # Ensure any child eng2rb still holding $mnt exits before unmount
  i=0
  while [ $i -lt 10 ]; do
    alive=0
    for p in /proc/[0-9]*; do
      pid=${p#/proc/}
      [ "$pid" = "$$" ] && continue
      [ -r "$p/cmdline" ] || continue
      cmd=$(tr '\0' ' ' < "$p/cmdline" 2>/dev/null || true)
      case "$cmd" in
        *"/eng2rb"*"$mnt"*|*"eng2rb $mnt"*) alive=1; break ;;
      esac
    done
    [ "$alive" -eq 0 ] && break
    sleep 0.1
    i=$((i + 1))
  done
  if [ "$i" -ge 10 ]; then
    for p in /proc/[0-9]*; do
      pid=${p#/proc/}
      [ "$pid" = "$$" ] && continue
      [ -r "$p/cmdline" ] || continue
      cmd=$(tr '\0' ' ' < "$p/cmdline" 2>/dev/null || true)
      case "$cmd" in
        *"/eng2rb"*"$mnt"*|*"eng2rb $mnt"*) kill -9 "$pid" 2>/dev/null || true ;;
      esac
    done
  fi
  rm -f "$pf" "$rf" "$rf".tmp.* "$(eng2rb_phase_file "$slot")" 2>/dev/null || true
}

track_open_on_mount() {
  mnt=$1
  ch_mnt=$2
  for fd in /proc/[0-9]*/fd/*; do
    [ -L "$fd" ] || continue
    tgt=$(readlink "$fd" 2>/dev/null) || continue
    case "$tgt" in
      "$mnt/"*|"$ch_mnt/"*)
        case "$tgt" in
          *.mp3|*.MP3|*.wav|*.WAV|*.aif|*.AIF|*.aiff|*.AIFF|*.flac|*.FLAC|*.m4a|*.M4A|*.aac|*.AAC|*.ogg|*.OGG|*.alac|*.ALAC)
            return 0
            ;;
        esac
        ;;
    esac
  done
  return 1
}

try_fast_playlists_sync() {
  slot=$1
  mnt=$(slot_mnt "$slot")
  shdir=$(eng2rb_shadow_base "$slot")
  upper="$shdir/upper"
  mkdir -p "$upper" 2>/dev/null || {
    log "eng2rb[usb$slot]: fast-playlists cannot create shadow dir $upper"
    return 1
  }
  echo "$shdir" > "$(eng2rb_shadow_dir_file "$slot")"
  rc=0
  if [ "$TIMEOUT_MODE" != "none" ]; then
    run_with_timeout 15 "$ENG2RB_BIN" "$mnt" --out-root "$upper" --fast-playlists >> "$LOG" 2>&1 || rc=$?
  else
    "$ENG2RB_BIN" "$mnt" --out-root "$upper" --fast-playlists >> "$LOG" 2>&1 || rc=$?
  fi
  if [ "$rc" -eq 0 ] && [ -f "$upper/PIONEER/rekordbox/export.pdb" ]; then
    log "eng2rb[usb$slot]: fast-playlists READY ($mnt -> $upper)"
    return 0
  fi
  log "eng2rb[usb$slot]: fast-playlists rc=$rc on $mnt"
  return 1
}

start_eng2rb_phase() {
  slot=$1
  phase=$2 # 1 = fast-playlists, 2 = full waveform analysis
  mnt=$(slot_mnt "$slot")
  [ "$DUALBOOTDENONENGINE_AUTO_ANALYZE" = "1" ] || return 0
  [ -n "$ENG2RB_BIN" ] && [ -x "$ENG2RB_BIN" ] || return 0
  [ -d "$mnt" ] && mountpoint -q "$mnt" 2>/dev/null || return 0
  if [ -e "$mnt/DUALBOOTDENONENGINE-WAVE-OFF" ] || [ -e "$mnt/ENGINEX-RB-OFF" ]; then
    log "eng2rb[usb$slot]: opt-out marker found — skipping $mnt"
    return 0
  fi
  stop_eng2rb_for_slot "$slot"
  shdir=$(eng2rb_shadow_base "$slot")
  upper="$shdir/upper"
  mkdir -p "$upper" 2>/dev/null || {
    log "eng2rb[usb$slot]: cannot create shadow dir $upper — skipping"
    return 0
  }
  echo "$shdir" > "$(eng2rb_shadow_dir_file "$slot")"
  echo "$phase" > "$(eng2rb_phase_file "$slot")"
  pf=$(eng2rb_pid_file "$slot")
  rf=$(eng2rb_rc_file "$slot")
  rm -f "$rf" 2>/dev/null || true
  extra_flag=""
  [ "$phase" = "1" ] && extra_flag="--fast-playlists"
  (
    rc=0
    if [ "$phase" = "1" ]; then
      if [ -n "$extra_flag" ]; then
        "$ENG2RB_BIN" "$mnt" --out-root "$upper" "$extra_flag" >> "$LOG" 2>&1 || rc=$?
      else
        "$ENG2RB_BIN" "$mnt" --out-root "$upper" >> "$LOG" 2>&1 || rc=$?
      fi
    elif command -v ionice >/dev/null 2>&1 && command -v nice >/dev/null 2>&1; then
      ionice -c 3 nice -n 15 "$ENG2RB_BIN" "$mnt" --out-root "$upper" >> "$LOG" 2>&1 || rc=$?
    elif command -v ionice >/dev/null 2>&1; then
      ionice -c 3 "$ENG2RB_BIN" "$mnt" --out-root "$upper" >> "$LOG" 2>&1 || rc=$?
    elif command -v nice >/dev/null 2>&1; then
      nice -n 15 "$ENG2RB_BIN" "$mnt" --out-root "$upper" >> "$LOG" 2>&1 || rc=$?
    else
      "$ENG2RB_BIN" "$mnt" --out-root "$upper" >> "$LOG" 2>&1 || rc=$?
    fi
    echo "$rc" > "$rf.tmp.$$" && mv -f "$rf.tmp.$$" "$rf"
  ) &
  echo $! > "$pf"
  log "eng2rb[usb$slot]: started phase=$phase shadow analysis pid=$! ($mnt -> $upper)"
}

build_bind_shadow_view() {
  mnt=$1
  upper=$2
  view=$3
  unmount_tree_under "$view"
  rm -rf "$view" 2>/dev/null || true
  mkdir -p "$view/PIONEER/rekordbox" "$view/PIONEER/USBANLZ" || return 1

  # Bind all top-level entries from physical drive read-only except PIONEER
  for entry in "$mnt"/*; do
    [ -e "$entry" ] || continue
    name=${entry##*/}
    [ "$name" = "PIONEER" ] && continue
    if [ -d "$entry" ]; then
      mkdir -p "$view/$name"
      bind_ro "$entry" "$view/$name" || true
    elif [ -f "$entry" ]; then
      : > "$view/$name"
      bind_ro "$entry" "$view/$name" || true
    fi
  done

  # Preserve non-rekordbox/non-USBANLZ dirs under PIONEER (e.g. Artwork, DeviceLib)
  if [ -d "$mnt/PIONEER" ]; then
    for entry in "$mnt/PIONEER"/*; do
      [ -e "$entry" ] || continue
      name=${entry##*/}
      case "$name" in rekordbox|USBANLZ) continue ;; esac
      if [ -d "$entry" ]; then
        mkdir -p "$view/PIONEER/$name"
        bind_ro "$entry" "$view/PIONEER/$name" || true
      elif [ -f "$entry" ]; then
        : > "$view/PIONEER/$name"
        bind_ro "$entry" "$view/PIONEER/$name" || true
      fi
    done
  fi

  # Merged PIONEER/rekordbox: keep original files read-only, override export.pdb from shadow
  if [ -d "$mnt/PIONEER/rekordbox" ]; then
    for entry in "$mnt/PIONEER/rekordbox"/*; do
      [ -e "$entry" ] || continue
      name=${entry##*/}
      [ "$name" = "export.pdb" ] && continue
      if [ -d "$entry" ]; then
        mkdir -p "$view/PIONEER/rekordbox/$name"
        bind_ro "$entry" "$view/PIONEER/rekordbox/$name" || true
      elif [ -f "$entry" ]; then
        : > "$view/PIONEER/rekordbox/$name"
        bind_ro "$entry" "$view/PIONEER/rekordbox/$name" || true
      fi
    done
  fi
  for entry in "$upper/PIONEER/rekordbox"/*; do
    [ -f "$entry" ] || continue
    name=${entry##*/}
    : > "$view/PIONEER/rekordbox/$name"
    bind_ro "$entry" "$view/PIONEER/rekordbox/$name" || return 1
  done

  # Merged PIONEER/USBANLZ: original Pxxx/<hash> + newly generated shadow Pxxx/<hash>
  # Fast path: if a Pxxx bucket exists on only ONE side, bind the whole bucket in 1 mount call.
  for bsrc in "$mnt/PIONEER/USBANLZ"/P*; do
    [ -d "$bsrc" ] || continue
    bname=${bsrc##*/}
    dst_b="$view/PIONEER/USBANLZ/$bname"
    mkdir -p "$dst_b"
    if [ ! -d "$upper/PIONEER/USBANLZ/$bname" ]; then
      bind_ro "$bsrc" "$dst_b" || true
      continue
    fi
    for hdir in "$bsrc"/*; do
      [ -d "$hdir" ] || continue
      hname=${hdir##*/}
      dst="$dst_b/$hname"
      mkdir -p "$dst"
      bind_ro "$hdir" "$dst" || true
    done
  done
  for bsrc in "$upper/PIONEER/USBANLZ"/P*; do
    [ -d "$bsrc" ] || continue
    bname=${bsrc##*/}
    dst_b="$view/PIONEER/USBANLZ/$bname"
    mkdir -p "$dst_b"
    if [ ! -d "$mnt/PIONEER/USBANLZ/$bname" ]; then
      bind_ro "$bsrc" "$dst_b" || true
      continue
    fi
    for hdir in "$bsrc"/*; do
      [ -d "$hdir" ] || continue
      hname=${hdir##*/}
      dst="$dst_b/$hname"
      if [ ! -d "$mnt/PIONEER/USBANLZ/$bname/$hname" ]; then
        mkdir -p "$dst"
        bind_ro "$hdir" "$dst" || true
      fi
    done
  done
  return 0
}

shadow_view_sane() {
  src_mnt=$1
  tgt_mnt=$2
  [ -s "$tgt_mnt/PIONEER/rekordbox/export.pdb" ] || return 1
  for entry in "$src_mnt"/*; do
    [ -e "$entry" ] || continue
    name=${entry##*/}
    [ "$name" = "PIONEER" ] && continue
    [ -e "$tgt_mnt/$name" ] || return 1
    if [ -d "$entry" ]; then
      # Ensure directory bind actually propagated (not an empty stub dir)
      for sub in "$entry"/*; do
        [ -e "$sub" ] || break
        sname=${sub##*/}
        [ -e "$tgt_mnt/$name/$sname" ] || return 1
        break
      done
    fi
  done
  return 0
}

apply_shadow_mount() {
  slot=$1
  mnt=$(slot_mnt "$slot")
  ch_mnt=$(slot_ch_mnt "$slot")
  sf=$(eng2rb_shadow_dir_file "$slot")
  shdir=""
  [ -f "$sf" ] && shdir=$(cat "$sf" 2>/dev/null || true)
  [ -n "$shdir" ] && [ -s "$shdir/upper/PIONEER/rekordbox/export.pdb" ] || return 1

  unmount_tree_under "$ch_mnt"
  mkdir -p "$ch_mnt"

  # Preferred: read-only multi-lower overlayfs (zero writes to USB/SD, no workdir needed on RK3288)
  if [ ! -f /tmp/eng2rb_ovl_disabled ] && grep -qw overlay /proc/filesystems 2>/dev/null; then
    ovl_err=""
    if ovl_err=$(mount -t overlay overlay -o "ro,lowerdir=$shdir/upper:$mnt" "$ch_mnt" 2>&1); then
      if shadow_view_sane "$mnt" "$ch_mnt"; then
        log "eng2rb[usb$slot]: mounted zero-write multi-lower overlayfs ($shdir/upper:$mnt -> $ch_mnt)"
        return 0
      fi
      unmount_tree_under "$ch_mnt"
    fi
    mkdir -p "$shdir/work"
    rm -rf "$shdir/work"/* 2>/dev/null || true
    if ovl_err2=$(mount -t overlay overlay -o "ro,lowerdir=$mnt,upperdir=$shdir/upper,workdir=$shdir/work" "$ch_mnt" 2>&1); then
      if shadow_view_sane "$mnt" "$ch_mnt"; then
        log "eng2rb[usb$slot]: mounted zero-write overlayfs ($mnt + $shdir/upper -> $ch_mnt)"
        return 0
      fi
      unmount_tree_under "$ch_mnt"
    fi
    : > /tmp/eng2rb_ovl_disabled 2>/dev/null || true
    if [ ! -f /tmp/eng2rb_ovl_err_logged ]; then
      : > /tmp/eng2rb_ovl_err_logged 2>/dev/null || true
      log "eng2rb[usb$slot]: overlayfs failed (${ovl_err:-n/a} | ${ovl_err2:-n/a}) — disabling overlayfs for session, using direct read-only bind view"
    else
      log "eng2rb[usb$slot]: overlayfs mount failed — falling back to direct read-only bind view"
    fi
  fi

  # Fallback: build read-only bind-mount view DIRECTLY inside $ch_mnt.
  # Never mount --bind "$shdir/view" "$ch_mnt": non-recursive bind hides all child mounts!
  unmount_tree_under "$shdir/view"
  rm -rf "$shdir/view" 2>/dev/null || true
  if build_bind_shadow_view "$mnt" "$shdir/upper" "$ch_mnt"; then
    if shadow_view_sane "$mnt" "$ch_mnt"; then
      log "eng2rb[usb$slot]: mounted zero-write direct bind view ($mnt + $shdir/upper -> $ch_mnt)"
      return 0
    fi
    log "eng2rb[usb$slot]: direct bind view failed sanity check — reverting to direct mount"
    unmount_tree_under "$ch_mnt"
  fi

  # Safety fallback: restore strictly READ-ONLY direct bind so USB stays playable & Engine DJ safe
  mkdir -p "$ch_mnt"
  bind_ro "$mnt" "$ch_mnt" || true
  enforce_ro_bind "$ch_mnt" "usb$slot-fallback" || true
  log "eng2rb[usb$slot]: shadow mount failed — reverted to direct read-only mount"
  return 1
}

refresh_slot_for_eng2rb() {
  slot=$1
  mnt=$(slot_mnt "$slot")
  ch_mnt=$(slot_ch_mnt "$slot")
  if track_open_on_mount "$mnt" "$ch_mnt"; then
    return 2
  fi
  notify_slot "$slot" "umount $mnt" >/dev/null 2>&1 || true
  sleep 0.2
  if ! apply_shadow_mount "$slot"; then
    notify_slot "$slot" "mount $mnt" >/dev/null 2>&1 || true
    return 1
  fi
  if notify_slot "$slot" "mount $mnt"; then
    log "eng2rb[usb$slot]: refreshed rbp with zero-write shadow library (physical drive untouched)"
    return 0
  fi
  return 1
}

drive_hub_label() {
  _d=$1
  _p=$2
  _pref="USB"
  if is_internal_drive "$_d"; then
    _pref="SATA"
  elif is_sd_card "$_d"; then
    _pref="SD"
  fi
  _lbl=$(blkid -s LABEL -o value "/dev/$_p" 2>/dev/null | tr -cd 'A-Za-z0-9_-' | cut -c1-16 || true)
  if [ -n "$_lbl" ]; then
    echo "${_pref}_${_lbl}_${_d}"
  else
    echo "${_pref}_${_d}"
  fi
}

cleanup_hub2_mounts() {
  unmount_tree_under "$CH_MNT2"
  if mountpoint -q "$CH_MNT2" 2>/dev/null; then
    umount "$CH_MNT2" 2>/dev/null || umount -l "$CH_MNT2" 2>/dev/null || true
  fi
  unmount_tree_under "$EXTRA_MNT_BASE"
  if [ -d "$EXTRA_MNT_BASE" ]; then
    for _ed in "$EXTRA_MNT_BASE"/*; do
      [ -d "$_ed" ] && rmdir "$_ed" 2>/dev/null || true
    done
    rmdir "$EXTRA_MNT_BASE" 2>/dev/null || true
  fi
  if mountpoint -q "$MNT2" 2>/dev/null; then
    umount "$MNT2" 2>/dev/null || umount -l "$MNT2" 2>/dev/null || true
  fi
}

# Build a zero-write, kernel read-only Multi-Drive Hub directly inside $CH_MNT2 so
# Pioneer rbp (hardcoded to 2 UI slots) can browse & play 3+ drives simultaneously
# (SATA + SD + multiple USBs + rear USBs) via USB2 -> FOLDERS.
apply_hub2_mount() {
  _devs="$1"
  if track_open_on_mount "$EXTRA_MNT_BASE" "$CH_MNT2" || track_open_on_mount "$MNT2" "$CH_MNT2"; then
    return 2
  fi
  stop_eng2rb_for_slot 2
  notify_slot 2 "umount $MNT2" >/dev/null 2>&1 || true
  sleep 0.15
  cleanup_hub2_mounts
  cleanup_shadow_slot 2

  mkdir -p "$MNT2" "$CH_MNT2" "$EXTRA_MNT_BASE"
  # Small tmpfs root solely for holding read-only subfolder mountpoints
  if ! mount -t tmpfs -o size=1m,mode=0755 tmpfs "$CH_MNT2" 2>/dev/null; then
    log "hub2: failed to mount tmpfs at $CH_MNT2"
    return 1
  fi
  # Marker tmpfs on $MNT2 so mountpoint checks succeed consistently
  mount -t tmpfs -o size=1m,mode=0555,ro tmpfs "$MNT2" 2>/dev/null || true

  _mounted_cnt=0
  _mounted_list=""
  for _d in $_devs; do
    _part=$(find_partition "$_d") || { log "hub2: no usable partition on $_d"; continue; }
    _ext="$EXTRA_MNT_BASE/$_d"
    mkdir -p "$_ext"
    if ! mount_part_with_fallback "$_part" "$_ext"; then
      rmdir "$_ext" 2>/dev/null || true
      continue
    fi
    _lbl=$(drive_hub_label "$_d" "$_part")
    mkdir -p "$CH_MNT2/$_lbl"
    if bind_ro "$_ext" "$CH_MNT2/$_lbl"; then
      enforce_ro_bind "$CH_MNT2/$_lbl" "hub2-$_d" || true
      _mounted_cnt=$((_mounted_cnt + 1))
      _mounted_list="$_mounted_list $_d($_lbl)"
    else
      umount "$_ext" 2>/dev/null || umount -l "$_ext" 2>/dev/null || true
      rmdir "$_ext" 2>/dev/null || true
    fi
  done

  # Lock the hub root itself read-only so rbp cannot write anything into it
  mount -o remount,ro "$CH_MNT2" 2>/dev/null || true

  if [ "$_mounted_cnt" -eq 0 ]; then
    cleanup_hub2_mounts
    log "hub2: no extra drives could be mounted"
    return 1
  fi
  log "hub2: mounted $_mounted_cnt read-only drives in USB2 hub:$_mounted_list"
  notify_slot 2 "mount $MNT2" >/dev/null 2>&1 || return 2
  return 0
}

detach_finish_slot() {
  slot=$1
  mnt=$(slot_mnt "$slot")
  ch_mnt=$(slot_ch_mnt "$slot")
  stop_eng2rb_for_slot "$slot"
  if [ "$slot" = "2" ] && [ -d "$EXTRA_MNT_BASE" ]; then
    cleanup_hub2_mounts
  fi
  unmount_tree_under "$ch_mnt"
  if mountpoint -q "$ch_mnt" 2>/dev/null; then
    umount "$ch_mnt" 2>/dev/null || umount -l "$ch_mnt" 2>/dev/null || true
    log "detach[usb$slot]: unmounted $ch_mnt"
  fi
  cleanup_shadow_slot "$slot"
  if mountpoint -q "$mnt" 2>/dev/null; then
    umount "$mnt" 2>/dev/null || umount -l "$mnt" 2>/dev/null || true
    log "detach[usb$slot]: unmounted $mnt"
  fi
  rmdir "$ch_mnt" 2>/dev/null || true
  rmdir "$mnt" 2>/dev/null || true
}

detach_slot() {
  slot=$1
  mnt=$(slot_mnt "$slot")
  log "detach[usb$slot]: notifying rbp & flushing"
  stop_eng2rb_for_slot "$slot"
  notify_slot "$slot" "umount $mnt" >/dev/null 2>&1 || true
  sleep 0.25
  sync
  detach_finish_slot "$slot"
}

detach_both_slots() {
  log "detach[usb1+usb2]: notifying rbp & single batched flush"
  stop_eng2rb_for_slot 1
  stop_eng2rb_for_slot 2
  notify_slot 1 "umount $MNT1" >/dev/null 2>&1 || true
  notify_slot 2 "umount $MNT2" >/dev/null 2>&1 || true
  sleep 0.25
  sync
  detach_finish_slot 1
  detach_finish_slot 2
}

build_all_drives_csv() {
  _src="${1:-}"
  [ -n "$_src" ] || _src=$(list_storage_devs | tr '\n' ' ')
  _out=""
  for _d in $_src; do
    [ -n "$_d" ] || continue
    _k="usb"
    if is_internal_drive "$_d"; then
      _k="int"
    elif is_sd_card "$_d"; then
      _k="sd"
    fi
    _out="${_out:+$_out,}$_d:$_k"
  done
  echo "$_out"
}

write_state() {
  s1=$1; n1=$2; s2=$3; n2=$4; ej_cnt=$5; ejecting=$6
  rb1=0; rb2=0; i1=0; i2=0; sd1=0; sd2=0; rem=0
  [ -n "$s1" ] && { [ -f "$MNT1/PIONEER/rekordbox/export.pdb" ] || [ -f "$CH_MNT1/PIONEER/rekordbox/export.pdb" ]; } && rb1=1
  [ -n "$s2" ] && { [ -f "$MNT2/PIONEER/rekordbox/export.pdb" ] || [ -f "$CH_MNT2/PIONEER/rekordbox/export.pdb" ]; } && rb2=1
  if [ -n "$s1" ]; then
    if is_sd_card "$s1"; then sd1=1; fi
    if is_internal_drive "$s1"; then i1=1; else rem=$((rem + 1)); fi
  fi
  if [ -n "$s2" ]; then
    if is_sd_card "$s2"; then sd2=1; fi
    if is_internal_drive "$s2"; then i2=1; else rem=$((rem + 1)); fi
  fi
  mounted=0
  [ -n "$s1" ] && mounted=$((mounted + 1))
  [ -n "$s2" ] && mounted=$((mounted + 1))
  drives_csv=$(build_all_drives_csv "${all_devs:-}")
  tmp="$STATE_FILE.tmp.$$"
  cat > "$tmp" <<EOF
slot1=$s1
slot1_notified=$n1
slot1_rb=$rb1
slot1_internal=$i1
slot1_is_sd=$sd1
slot2=$s2
slot2_notified=$n2
slot2_rb=$rb2
slot2_internal=$i2
slot2_is_sd=$sd2
hub2_active=${hub2_active:-0}
hub2_devs=${hub2_devs:-}
swap_pin_dev=${swap_pin_dev:-}
swap_pin_slot=${swap_pin_slot:-0}
all_drives=$drives_csv
mounted=$mounted
removable_mounted=$rem
ejected=$ej_cnt
ejecting=$ejecting
EOF
  mv -f "$tmp" "$STATE_FILE" 2>/dev/null || true
}

run() {
  log "=== usb-watch run: mode=$WATCH_MODE chroot=$CHROOT timeout_mode=$TIMEOUT_MODE poll=${POLL}s eng2rb=${ENG2RB_BIN:-none} auto_analyze=$DUALBOOTDENONENGINE_AUTO_ANALYZE ro_protect=1 ==="
  cur1=""; notif1=0; fail1_ts=""; fail1_cnt=0; pend_ref1=0; pend_log1=0; need_eng1=0; retry_eng1_at=0
  cur2=""; notif2=0; fail2_ts=""; fail2_cnt=0; pend_ref2=0; pend_log2=0; need_eng2=0; retry_eng2_at=0
  hub2_active=0; hub2_devs=""; hub2_log_wait=0
  swap_pin_dev=""; swap_pin_slot=0
  last_state_sig=""
  last_devs=""
  last_rbp=$(rbp_pid)
  : > "$EJECTED_FILE" 2>/dev/null || true
  rm -f "$EJECT_REQ" 2>/dev/null || true

  while :; do
    # Allow slow spin-up HDDs (e.g. 4TB 2.5"/3.5") to retry every ~8s instead of permanent skip
    if [ -n "$fail1_ts" ]; then
      fail1_cnt=$((fail1_cnt + 1))
      if [ "$fail1_cnt" -ge 32 ]; then fail1_ts=""; fail1_cnt=0; fi
    fi
    if [ -n "$fail2_ts" ]; then
      fail2_cnt=$((fail2_cnt + 1))
      if [ "$fail2_cnt" -ge 32 ]; then fail2_ts=""; fail2_cnt=0; fi
    fi

    all_devs=$(list_storage_devs | tr '\n' ' ')
    if [ "$all_devs" != "$last_devs" ]; then
      prune_ejected "$all_devs"
      fail1_ts=""; fail1_cnt=0; fail2_ts=""; fail2_cnt=0
      last_devs="$all_devs"
    fi
    rbp=$(rbp_pid)

    # Handle physical Media Eject / HUD Drive Switcher / CLI requests
    if [ -f "$EJECT_REQ" ]; then
      req=$(tr -d '\r\n' < "$EJECT_REQ" 2>/dev/null | awk '{$1=$1; print}')
      rm -f "$EJECT_REQ" 2>/dev/null || true
      [ -n "$req" ] || req="toggle"
      log "eject request received: '$req' (cur1='$cur1' cur2='$cur2' hub2=$hub2_active pin='$swap_pin_dev')"
      write_state "$cur1" "$notif1" "$cur2" "$notif2" 0 1
      last_state_sig=""

      case "$req" in
        1)
          if [ -n "$cur1" ]; then
            if is_internal_drive "$cur1"; then
              log "eject[usb1]: REFUSED eject of internal drive $cur1"
            else
              [ "$swap_pin_dev" = "$cur1" ] && { swap_pin_dev=""; swap_pin_slot=0; }
              detach_slot 1; mark_ejected "$cur1"; cur1=""; notif1=0; pend_ref1=0
            fi
          fi
          ;;
        2)
          if [ "$hub2_active" -eq 1 ]; then
            _rem_ej=0
            for _hd in $hub2_devs; do
              if ! is_internal_drive "$_hd"; then
                mark_ejected "$_hd"; _rem_ej=1
              else
                log "eject[usb2-hub]: REFUSED eject of internal drive $_hd"
              fi
            done
            if [ "$_rem_ej" -eq 1 ]; then
              detach_slot 2; cur2=""; notif2=0; pend_ref2=0; need_eng2=0; hub2_active=0; hub2_devs=""
              log "eject[usb2-hub]: safely unmounted removable hub drives"
            fi
          elif [ -n "$cur2" ]; then
            if is_internal_drive "$cur2"; then
              log "eject[usb2]: REFUSED eject of internal drive $cur2"
            else
              [ "$swap_pin_dev" = "$cur2" ] && { swap_pin_dev=""; swap_pin_slot=0; }
              detach_slot 2; mark_ejected "$cur2"; cur2=""; notif2=0; pend_ref2=0
            fi
          fi
          ;;
        sd)
          sd_ej=0
          if [ -n "$cur1" ] && is_sd_card "$cur1"; then
            detach_slot 1; mark_ejected "$cur1"; cur1=""; notif1=0; pend_ref1=0; sd_ej=1
            log "eject[sd]: safely unmounted SD card from usb1"
          fi
          if [ "$hub2_active" -eq 1 ]; then
            for _hd in $hub2_devs; do
              if is_sd_card "$_hd"; then
                mark_ejected "$_hd"; sd_ej=1
                log "eject[sd]: marked SD card $_hd ejected from usb2 hub"
              fi
            done
          elif [ -n "$cur2" ] && is_sd_card "$cur2"; then
            detach_slot 2; mark_ejected "$cur2"; cur2=""; notif2=0; pend_ref2=0; sd_ej=1
            log "eject[sd]: safely unmounted SD card from usb2"
          fi
          [ "$sd_ej" -eq 0 ] && log "eject[sd]: no mounted SD card found"
          ;;
        force-1)
          if [ -n "$cur1" ]; then
            [ "$swap_pin_dev" = "$cur1" ] && { swap_pin_dev=""; swap_pin_slot=0; }
            detach_slot 1; mark_ejected "$cur1"; cur1=""; notif1=0
          fi
          ;;
        force-2)
          if [ -n "$cur2" ] || [ "$hub2_active" -eq 1 ]; then
            [ "$swap_pin_dev" = "$cur2" ] && { swap_pin_dev=""; swap_pin_slot=0; }
            for _hd in $hub2_devs; do mark_ejected "$_hd"; done
            [ -n "$cur2" ] && mark_ejected "$cur2"
            detach_slot 2; cur2=""; notif2=0; hub2_active=0; hub2_devs=""
          fi
          ;;
        force-all)
          swap_pin_dev=""; swap_pin_slot=0
          if [ -n "$cur1" ] && { [ -n "$cur2" ] || [ "$hub2_active" -eq 1 ]; }; then
            for _hd in $hub2_devs; do mark_ejected "$_hd"; done
            detach_both_slots; mark_ejected "$cur1"; [ -n "$cur2" ] && mark_ejected "$cur2"
            cur1=""; notif1=0; cur2=""; notif2=0; hub2_active=0; hub2_devs=""
          elif [ -n "$cur1" ]; then
            detach_slot 1; mark_ejected "$cur1"; cur1=""; notif1=0
          elif [ -n "$cur2" ] || [ "$hub2_active" -eq 1 ]; then
            for _hd in $hub2_devs; do mark_ejected "$_hd"; done
            detach_slot 2; [ -n "$cur2" ] && mark_ejected "$cur2"
            cur2=""; notif2=0; hub2_active=0; hub2_devs=""
          fi
          ;;
        remount)
          : > "$EJECTED_FILE" 2>/dev/null || true
          swap_pin_dev=""; swap_pin_slot=0
          fail1_ts=""; fail2_ts=""
          ;;
        hub)
          swap_pin_dev=""; swap_pin_slot=0
          log "hub2: returned to automatic multi-drive hub mode"
          ;;
        swap\ *|swap:*)
          sw_dev=$(printf '%s' "$req" | sed -n 's/^swap[ :]//p' | tr -cd 'A-Za-z0-9_-')
          case " $all_devs " in
            *" $sw_dev "*)
              if [ -z "$sw_dev" ]; then
                log "swap: empty target device"
              elif [ "$cur1" = "$sw_dev" ]; then
                log "swap: $sw_dev already active with full playlists on usb1"
                printf 'browse_usb1\n' >> /tmp/dualboot_hud_cmd 2>/dev/null || true
              elif [ "$hub2_active" -eq 0 ] && [ "$cur2" = "$sw_dev" ]; then
                log "swap: $sw_dev already active with full playlists on usb2"
                printf 'browse_usb2\n' >> /tmp/dualboot_hud_cmd 2>/dev/null || true
              else
                target_slot=2
                if [ "$hub2_active" -eq 0 ] && [ -n "$cur2" ] && is_internal_drive "$cur2" && [ -n "$cur1" ] && ! is_internal_drive "$cur1"; then
                  target_slot=1
                fi
                if [ "$target_slot" = "2" ]; then
                  if track_open_on_mount "$EXTRA_MNT_BASE" "$CH_MNT2" || track_open_on_mount "$MNT2" "$CH_MNT2"; then
                    log "swap: REFUSED swapping usb2 to $sw_dev — audio track currently playing on usb2"
                  else
                    clear_ejected "$sw_dev"
                    detach_slot 2
                    hub2_active=0; hub2_devs=""; cur2=""; notif2=0; pend_ref2=0; need_eng2=0; fail2_ts=""
                    log "swap[usb2]: promoting $sw_dev to full-playlist slot 2"
                    attach_slot 2 "$sw_dev"
                    src=$?
                    if [ $src -eq 0 ] || [ $src -eq 2 ]; then
                      cur2="$sw_dev"
                      [ $src -eq 0 ] && notif2=1 || notif2=0
                      swap_pin_dev="$sw_dev"; swap_pin_slot=2
                      if has_engine_mdb "$MNT2" && ! shadow_pdb_ready 2; then
                        need_eng2=1
                      else
                        need_eng2=2
                      fi
                      log "swap[usb2]: pinned $sw_dev with full playlists (usb1='$cur1' untouched)"
                      ( sleep 0.4; printf 'browse_usb2\n' >> /tmp/dualboot_hud_cmd 2>/dev/null || true ) &
                    else
                      log "swap[usb2]: FAILED to attach $sw_dev (rc=$src)"
                    fi
                  fi
                else
                  if track_open_on_mount "$MNT1" "$CH_MNT1"; then
                    log "swap: REFUSED swapping usb1 to $sw_dev — audio track currently playing on usb1"
                  else
                    clear_ejected "$sw_dev"
                    detach_slot 1
                    cur1=""; notif1=0; pend_ref1=0; need_eng1=0; fail1_ts=""
                    log "swap[usb1]: promoting $sw_dev to full-playlist slot 1"
                    attach_slot 1 "$sw_dev"
                    src=$?
                    if [ $src -eq 0 ] || [ $src -eq 2 ]; then
                      cur1="$sw_dev"
                      [ $src -eq 0 ] && notif1=1 || notif1=0
                      swap_pin_dev="$sw_dev"; swap_pin_slot=1
                      if has_engine_mdb "$MNT1" && ! shadow_pdb_ready 1; then
                        need_eng1=1
                      else
                        need_eng1=2
                      fi
                      log "swap[usb1]: pinned $sw_dev with full playlists"
                      ( sleep 0.4; printf 'browse_usb1\n' >> /tmp/dualboot_hud_cmd 2>/dev/null || true ) &
                    else
                      log "swap[usb1]: FAILED to attach $sw_dev (rc=$src)"
                    fi
                  fi
                fi
              fi
              ;;
            *)
              log "swap: device '$sw_dev' not currently connected"
              ;;
          esac
          ;;
        cycle)
          # Rotate waiting 3rd+ drive (e.g. SD card) into a removable slot (never internal!)
          swap_pin_dev=""; swap_pin_slot=0
          if [ -n "$cur2" ] && ! is_internal_drive "$cur2" && [ "$hub2_active" -eq 0 ]; then
            detach_slot 2; mark_ejected "$cur2"; cur2=""; notif2=0
          elif [ -n "$cur1" ] && ! is_internal_drive "$cur1"; then
            detach_slot 1; mark_ejected "$cur1"; cur1=""; notif1=0
          else
            log "eject[cycle]: REFUSED — no removable slot available"
          fi
          ;;
        eject_removable|all|toggle|*)
          e1=0; e2=0
          [ -n "$cur1" ] && ! is_internal_drive "$cur1" && e1=1
          if [ "$hub2_active" -eq 1 ]; then
            for _hd in $hub2_devs; do
              ! is_internal_drive "$_hd" && e2=1
            done
          elif [ -n "$cur2" ] && ! is_internal_drive "$cur2"; then
            e2=1
          fi
          [ -n "$cur1" ] && [ "$e1" -eq 0 ] && log "eject[usb1]: REFUSED eject of internal drive $cur1"
          [ -n "$cur2" ] && [ "$hub2_active" -eq 0 ] && [ "$e2" -eq 0 ] && log "eject[usb2]: REFUSED eject of internal drive $cur2"
          if [ "$e1" -eq 1 ] && [ "$e2" -eq 1 ]; then
            swap_pin_dev=""; swap_pin_slot=0
            for _hd in $hub2_devs; do ! is_internal_drive "$_hd" && mark_ejected "$_hd"; done
            detach_both_slots
            mark_ejected "$cur1"; [ -n "$cur2" ] && [ "$hub2_active" -eq 0 ] && mark_ejected "$cur2"
            cur1=""; notif1=0; cur2=""; notif2=0; hub2_active=0; hub2_devs=""
            log "eject: all removable drives safely unmounted (batched)"
          elif [ "$e1" -eq 1 ]; then
            [ "$swap_pin_dev" = "$cur1" ] && { swap_pin_dev=""; swap_pin_slot=0; }
            detach_slot 1; mark_ejected "$cur1"; cur1=""; notif1=0
            log "eject: usb1 removable drive safely unmounted"
          elif [ "$e2" -eq 1 ]; then
            if [ "$hub2_active" -eq 1 ]; then
              for _hd in $hub2_devs; do ! is_internal_drive "$_hd" && mark_ejected "$_hd"; done
              hub2_active=0; hub2_devs=""
              detach_slot 2; cur2=""; notif2=0; need_eng2=0
              log "eject: usb2 hub removable drives safely unmounted"
            else
              [ "$swap_pin_dev" = "$cur2" ] && { swap_pin_dev=""; swap_pin_slot=0; }
              detach_slot 2; mark_ejected "$cur2"; cur2=""; notif2=0
              log "eject: usb2 removable drive safely unmounted"
            fi
          elif [ -z "$cur1" ] && [ -z "$cur2" ] && [ "$hub2_active" -eq 0 ] && [ "$req" != "all" ]; then
            : > "$EJECTED_FILE" 2>/dev/null || true
            swap_pin_dev=""; swap_pin_slot=0
            fail1_ts=""; fail2_ts=""
            log "eject: remount enabled for connected drives"
          fi
          ;;
      esac
    fi

    # Detach vanished devices (keep remaining slot untouched!)
    if [ -n "$cur1" ]; then
      case " $all_devs " in
        *" $cur1 "*) : ;;
        *)
          [ "$swap_pin_dev" = "$cur1" ] && { swap_pin_dev=""; swap_pin_slot=0; }
          log "usb1: $cur1 unplugged"; detach_slot 1; cur1=""; notif1=0; pend_ref1=0; need_eng1=0
          ;;
      esac
    fi
    if [ "$hub2_active" -eq 0 ] && [ -n "$cur2" ]; then
      case " $all_devs " in
        *" $cur2 "*) : ;;
        *)
          [ "$swap_pin_dev" = "$cur2" ] && { swap_pin_dev=""; swap_pin_slot=0; }
          log "usb2: $cur2 unplugged"; detach_slot 2; cur2=""; notif2=0; pend_ref2=0; need_eng2=0
          ;;
      esac
    fi
    if [ -n "$swap_pin_dev" ]; then
      case " $all_devs " in
        *" $swap_pin_dev "*) : ;;
        *) swap_pin_dev=""; swap_pin_slot=0 ;;
      esac
    fi

    # Re-notify existing mounted slots if rbp restarted
    if [ -n "$rbp" ] && [ "$rbp" != "$last_rbp" ]; then
      sleep 1
      if [ -n "$cur1" ]; then notif1=0; pend_ref1=0; fi
      if [ -n "$cur2" ] || [ "$hub2_active" -eq 1 ]; then notif2=0; pend_ref2=0; fi
      log "rbp restarted ($last_rbp -> $rbp), scheduling re-notify"
    fi

    # Build prioritized candidate list: Rekordbox -> Internal SATA -> removable USB/SD
    rb_cands=""; int_cands=""; other_cands=""
    extra_cands=""; extra_cnt=0
    for d in $all_devs; do
      is_ejected "$d" && continue
      if [ "$d" != "$cur1" ]; then
        extra_cands="${extra_cands:+$extra_cands }$d"
        extra_cnt=$((extra_cnt + 1))
      fi
      [ "$d" = "$cur1" ] && continue
      [ "$hub2_active" -eq 0 ] && [ "$d" = "$cur2" ] && continue
      if has_rekordbox_hint "$d"; then
        rb_cands="$rb_cands $d"
      elif is_internal_drive "$d"; then
        int_cands="$int_cands $d"
      else
        other_cands="$other_cands $d"
      fi
    done
    cands="$rb_cands $int_cands $other_cands"

    # Fill empty slot 1 (gets native/shadow playlists!)
    if [ -z "$cur1" ]; then
      for d in $cands; do
        [ "$hub2_active" -eq 0 ] && [ "$d" = "$cur2" ] && continue
        [ "$d" = "$fail1_ts" ] && continue
        log "attach[usb1]: trying $d (mode=$WATCH_MODE)"
        attach_slot 1 "$d"
        rc=$?
        if [ $rc -eq 0 ]; then
          cur1="$d"; notif1=1; fail1_ts=""; pend_ref1=0
          if has_engine_mdb "$MNT1" && ! shadow_pdb_ready 1; then
            need_eng1=1
          else
            need_eng1=2
          fi
          break
        elif [ $rc -eq 2 ]; then
          cur1="$d"; notif1=0; fail1_ts=""; pend_ref1=0
          if has_engine_mdb "$MNT1" && ! shadow_pdb_ready 1; then
            need_eng1=1
          else
            need_eng1=2
          fi
          break
        else
          fail1_ts="$d"
        fi
      done
    fi

    # Recompute extra drives (everything connected & non-ejected except cur1)
    if [ -n "$cur1" ]; then
      extra_cands=""; extra_cnt=0
      for d in $all_devs; do
        is_ejected "$d" && continue
        [ "$d" = "$cur1" ] && continue
        extra_cands="${extra_cands:+$extra_cands }$d"
        extra_cnt=$((extra_cnt + 1))
      done
    fi

    # Multi-Drive Hub mode on usb2 when 3+ drives are connected simultaneously (cur1 + >=2 extras)
    # Skipped when the user explicitly pinned a drive via the on-screen Drive Switcher (`swap <dev>`).
    if [ -z "$swap_pin_dev" ] && [ -n "$cur1" ] && [ "$extra_cnt" -ge 2 ]; then
      if [ "$hub2_active" -eq 0 ] || [ "$extra_cands" != "$hub2_devs" ]; then
        log "hub2: syncing read-only multi-drive hub (drives='$extra_cands')"
        apply_hub2_mount "$extra_cands"
        hrc=$?
        if [ $hrc -eq 0 ]; then
          hub2_active=1; hub2_devs="$extra_cands"; cur2="hub2"; notif2=1; need_eng2=0; pend_ref2=0; hub2_log_wait=0
          last_state_sig=""
        elif [ $hrc -eq 2 ]; then
          if [ "$hub2_log_wait" -eq 0 ]; then
            log "hub2: refresh deferred — audio track currently playing from usb2"
            hub2_log_wait=1
          fi
        else
          # Stay safe: avoid tight retry spam
          hub2_devs="$extra_cands"
        fi
      fi
    elif [ "$hub2_active" -eq 1 ] && [ "$extra_cnt" -lt 2 ]; then
      # Demote back to normal 1:1 usb2 mode so the remaining single drive gets full playlists!
      if ! track_open_on_mount "$EXTRA_MNT_BASE" "$CH_MNT2" && ! track_open_on_mount "$MNT2" "$CH_MNT2"; then
        log "hub2: <=1 extra drive remaining — switching usb2 back to direct playlist mode"
        detach_slot 2
        hub2_active=0; hub2_devs=""; cur2=""; notif2=0; need_eng2=0; pend_ref2=0; hub2_log_wait=0
        last_state_sig=""
      fi
    fi

    # Normal 1:1 slot 2 fill when <= 2 drives connected
    if [ "$hub2_active" -eq 0 ] && [ -z "$cur2" ] && [ "$extra_cnt" -le 1 ]; then
      for d in $extra_cands; do
        [ "$d" = "$cur1" ] && continue
        [ "$d" = "$fail2_ts" ] && continue
        log "attach[usb2]: trying $d (mode=$WATCH_MODE)"
        attach_slot 2 "$d"
        rc=$?
        if [ $rc -eq 0 ]; then
          cur2="$d"; notif2=1; fail2_ts=""; pend_ref2=0
          if has_engine_mdb "$MNT2" && ! shadow_pdb_ready 2; then
            need_eng2=1
          else
            need_eng2=2
          fi
          break
        elif [ $rc -eq 2 ]; then
          cur2="$d"; notif2=0; fail2_ts=""; pend_ref2=0
          if has_engine_mdb "$MNT2" && ! shadow_pdb_ready 2; then
            need_eng2=1
          else
            need_eng2=2
          fi
          break
        else
          fail2_ts="$d"
        fi
      done
    fi

    # Retry pending FIFO notifications when rbp becomes ready
    if [ -n "$cur1" ] && [ "$notif1" -eq 0 ] && [ -n "$rbp" ]; then
      notify_slot 1 "mount $MNT1" && notif1=1
    fi
    if { [ -n "$cur2" ] || [ "$hub2_active" -eq 1 ]; } && [ "$notif2" -eq 0 ] && [ -n "$rbp" ]; then
      notify_slot 2 "mount $MNT2" && notif2=1
    fi

    # Check background eng2rb completion; refresh rbp ONLY on exit 0 and NO open audio file
    rf1=$(eng2rb_rc_file 1)
    if [ -f "$rf1" ]; then
      erc1=$(cat "$rf1" 2>/dev/null || echo 1)
      ep1=$(cat "$(eng2rb_phase_file 1)" 2>/dev/null || echo 2)
      rm -f "$rf1" "$(eng2rb_pid_file 1)" "$(eng2rb_phase_file 1)" 2>/dev/null || true
      if [ "$erc1" = "0" ] && [ -n "$cur1" ]; then
        pend_ref1=1; pend_log1=0
        [ "$ep1" = "1" ] && need_eng1=2
      elif [ "$erc1" = "3" ] && [ -n "$cur1" ]; then
        log "eng2rb[usb1]: deferred by lock contention — retrying phase=$ep1 in 6s"
        need_eng1=$ep1
        retry_eng1_at=$(( $(date +%s) + 6 ))
      else
        if [ "$erc1" = "1" ]; then
          log "eng2rb[usb1]: exited with error rc=1 (USB kept playable)"
        fi
        [ "$pend_ref1" -eq 0 ] && cleanup_shadow_slot 1
      fi
    fi
    if [ "$pend_ref1" -eq 1 ] && [ -n "$cur1" ] && [ "$notif1" -eq 1 ] && [ -n "$rbp" ]; then
      refresh_slot_for_eng2rb 1
      rrc=$?
      if [ $rrc -eq 0 ]; then
        pend_ref1=0; pend_log1=0; last_state_sig=""
      elif [ $rrc -eq 2 ] && [ "$pend_log1" -eq 0 ]; then
        log "eng2rb[usb1]: refresh deferred — audio track currently open on $MNT1"
        pend_log1=1
      fi
    fi

    rf2=$(eng2rb_rc_file 2)
    if [ -f "$rf2" ]; then
      erc2=$(cat "$rf2" 2>/dev/null || echo 1)
      ep2=$(cat "$(eng2rb_phase_file 2)" 2>/dev/null || echo 2)
      rm -f "$rf2" "$(eng2rb_pid_file 2)" "$(eng2rb_phase_file 2)" 2>/dev/null || true
      if [ "$erc2" = "0" ] && [ -n "$cur2" ]; then
        pend_ref2=1; pend_log2=0
        [ "$ep2" = "1" ] && need_eng2=2
      elif [ "$erc2" = "3" ] && [ -n "$cur2" ]; then
        log "eng2rb[usb2]: deferred by lock contention — retrying phase=$ep2 in 6s"
        need_eng2=$ep2
        retry_eng2_at=$(( $(date +%s) + 6 ))
      else
        if [ "$erc2" = "1" ]; then
          log "eng2rb[usb2]: exited with error rc=1 (USB kept playable)"
        fi
        [ "$pend_ref2" -eq 0 ] && cleanup_shadow_slot 2
      fi
    fi
    if [ "$pend_ref2" -eq 1 ] && [ -n "$cur2" ] && [ "$notif2" -eq 1 ] && [ -n "$rbp" ]; then
      refresh_slot_for_eng2rb 2
      rrc=$?
      if [ $rrc -eq 0 ]; then
        pend_ref2=0; pend_log2=0; last_state_sig=""
      elif [ $rrc -eq 2 ] && [ "$pend_log2" -eq 0 ]; then
        log "eng2rb[usb2]: refresh deferred — audio track currently open on $MNT2"
        pend_log2=1
      fi
    fi

    # Serialized eng2rb scheduler: NEVER launch both slots simultaneously (prevents lock drop).
    # Prioritize phase 1 (--fast-playlists) over phase 2 (full waveform decode).
    if ! eng2rb_any_running; then
      now_s=$(date +%s)
      if [ "$need_eng1" -eq 1 ] && [ -n "$cur1" ] && [ "$now_s" -ge "$retry_eng1_at" ]; then
        need_eng1=0; retry_eng1_at=0; start_eng2rb_phase 1 1
      elif [ "$hub2_active" -eq 0 ] && [ "$need_eng2" -eq 1 ] && [ -n "$cur2" ] && [ "$now_s" -ge "$retry_eng2_at" ]; then
        need_eng2=0; retry_eng2_at=0; start_eng2rb_phase 2 1
      elif [ "$need_eng1" -eq 2 ] && [ -n "$cur1" ] && [ "$now_s" -ge "$retry_eng1_at" ]; then
        need_eng1=0; retry_eng1_at=0; start_eng2rb_phase 1 2
      elif [ "$hub2_active" -eq 0 ] && [ "$need_eng2" -eq 2 ] && [ -n "$cur2" ] && [ "$now_s" -ge "$retry_eng2_at" ]; then
        need_eng2=0; retry_eng2_at=0; start_eng2rb_phase 2 2
      fi
    fi

    ej_cnt=$(grep -c '.' "$EJECTED_FILE" 2>/dev/null || true)
    [ -n "$ej_cnt" ] || ej_cnt=0
    state_sig="${cur1}|${notif1}|${cur2}|${notif2}|${hub2_active}|${hub2_devs}|${swap_pin_dev}|${all_devs}|${ej_cnt}"
    if [ "$state_sig" != "$last_state_sig" ]; then
      write_state "$cur1" "$notif1" "$cur2" "$notif2" "$ej_cnt" 0
      last_state_sig="$state_sig"
    fi
    last_rbp=$rbp
    sleep "$POLL"
  done
}

start() {
  if [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE" 2>/dev/null)" 2>/dev/null; then
    echo "already running (pid $(cat "$PIDFILE"))"
    return 0
  fi
  log "=== usb-watch start ==="
  nohup sh "$0" run >/dev/null 2>&1 &
  echo $! > "$PIDFILE"
  sleep 1
  echo "started pid $(cat "$PIDFILE")"
}

stop() {
  stop_eng2rb_for_slot 1
  stop_eng2rb_for_slot 2
  if [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE" 2>/dev/null)" 2>/dev/null; then
    kill "$(cat "$PIDFILE")" 2>/dev/null || true
    rm -f "$PIDFILE"
    echo "stopped"
  else
    echo "not running"
  fi
}

status() {
  echo "mode: $WATCH_MODE"
  echo "timeout_mode: $TIMEOUT_MODE"
  echo "eng2rb: ${ENG2RB_BIN:-none} (auto_analyze=$DUALBOOTDENONENGINE_AUTO_ANALYZE)"
  echo "pid: $(cat "$PIDFILE" 2>/dev/null || echo none)"
  echo "devs: $(list_storage_devs | tr '\n' ' ')"
  echo "usb1 mounted: $(mountpoint -q "$MNT1" 2>/dev/null && echo yes || echo no) (chroot: $(mountpoint -q "$CH_MNT1" 2>/dev/null && echo yes || echo no))"
  echo "usb2 mounted: $(mountpoint -q "$MNT2" 2>/dev/null && echo yes || echo no) (chroot: $(mountpoint -q "$CH_MNT2" 2>/dev/null && echo yes || echo no))"
  if [ -f "$STATE_FILE" ]; then
    echo "--- state ---"
    cat "$STATE_FILE"
  fi
  echo "--- log tail ---"
  tail -20 "$LOG" 2>/dev/null
}

case "${1:-}" in
  start)   start ;;
  stop)    stop ;;
  status)  status ;;
  run)     run ;;
  eject)       echo "${2:-eject_removable}" > "$EJECT_REQ"; echo "eject requested (${2:-eject_removable})" ;;
  eject-force) echo "force-${2:-all}" > "$EJECT_REQ"; echo "force eject requested (${2:-all})" ;;
  remount)     echo "remount" > "$EJECT_REQ"; echo "remount requested" ;;
  hub)         echo "hub" > "$EJECT_REQ"; echo "hub mode requested" ;;
  swap)        [ -n "${2:-}" ] || { echo "usage: $0 swap <dev>"; exit 1; }; echo "swap $2" > "$EJECT_REQ"; echo "swap requested ($2)" ;;
  cycle)       echo "cycle" > "$EJECT_REQ"; echo "cycle requested" ;;
  *) echo "usage: $0 start|stop|status|eject [1|2|sd|all]|eject-force [1|2|all]|remount|hub|swap <dev>|cycle"; exit 1 ;;
esac
