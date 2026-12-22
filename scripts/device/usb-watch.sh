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
#   with device/type == SD), excluding eMMC/system mounts.
# - Prime GO (JP11, mode=rear): watches rear USB controllers (usb3/usb4).
# - Reuses existing EngineX automounts via bind-mount when already mounted
#   (avoids double-mount issues on exFAT/FAT32).
# - Checks ALL partitions on each drive (not just partition 1), preferring
#   Rekordbox-exported partitions (PIONEER/rekordbox/export.pdb).
# - Handles safe eject via /tmp/dualboot_eject_req (written by Prime 4's
#   physical Media Eject button via knobshim2.so) or `usb-watch.sh eject`.
#   Also updates /tmp/dualboot_usb_state for LED & slot status feedback.
#
# Usage:  sh /data/usb-watch.sh start|stop|status|run|eject [1|2|all]|remount|cycle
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
BUSES="${USBWATCH_BUSES:-3 4}"
POLL="${USBWATCH_POLL:-0.25}"
TIMEOUT_BIN=/data/timeout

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

  # External SD card slot(s) (/dev/mmcblk* where device/type == SD)
  for blk in /sys/block/mmcblk*; do
    [ -e "$blk" ] || continue
    bname=${blk##*/}
    case "$bname" in *boot*|*rpmb*) continue ;; esac
    is_system_disk "$bname" && continue
    dtype=$(tr -d '\0\r\n ' < "$blk/device/type" 2>/dev/null | tr 'a-z' 'A-Z')
    if [ "$dtype" = "SD" ]; then
      echo "$bname"
    fi
  done
}

# Return the first non-usb1/usb2 host mountpoint for /dev/$part (decoded \040 -> space), if any
existing_mount_of() {
  part=$1
  awk -v dev="/dev/$part" '
    $1 == dev && $2 !~ /^\/media\/usb[12](\/|$)/ && $2 !~ /rbx3-run|xz-run/ {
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

mount_part_with_fallback() {
  part=$1
  mnt=$2

  # Reuse EngineX's existing mountpoint via bind-mount when available
  existing=$(existing_mount_of "$part")
  if [ -n "$existing" ] && mountpoint -q "$existing" 2>/dev/null; then
    if mount --bind "$existing" "$mnt" 2>/dev/null; then
      log "attach: bind-reused EngineX mount '$existing' (/dev/$part) -> $mnt"
      return 0
    fi
  fi

  fstype=$(blkid -s TYPE -o value "/dev/$part" 2>/dev/null)
  [ -n "$fstype" ] || fstype=vfat

  case "$fstype" in
    vfat|msdos)
      mount -t vfat -o flush,rw,noatime,shortname=mixed,dmask=000,fmask=000,codepage=437,iocharset=iso8859-1,usefree,utf8 "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (vfat full) -> $mnt"; return 0; }
      mount -t vfat -o rw,noatime,shortname=mixed,dmask=000,fmask=000,utf8 "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (vfat utf8) -> $mnt"; return 0; }
      mount -t vfat -o rw,noatime,shortname=mixed "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (vfat basic) -> $mnt"; return 0; }
      mount -t vfat -o rw,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (vfat minimal) -> $mnt"; return 0; }
      ;;
    exfat)
      mount -t exfat -o rw,noatime,iocharset=utf8 "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (exfat utf8) -> $mnt"; return 0; }
      mount -t exfat -o rw,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (exfat) -> $mnt"; return 0; }
      ;;
    hfsplus)
      mount -t hfsplus -o force,rw,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (hfsplus force) -> $mnt"; return 0; }
      mount -t hfsplus -o ro,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (hfsplus ro) -> $mnt"; return 0; }
      ;;
    ntfs|ntfs3)
      mount -t ntfs3 -o rw,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (ntfs3) -> $mnt"; return 0; }
      mount -o ro,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part (ntfs ro) -> $mnt"; return 0; }
      ;;
    *)
      mount -o rw,noatime "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part ($fstype rw) -> $mnt"; return 0; }
      mount "/dev/$part" "$mnt" 2>/dev/null && { log "attach: mounted /dev/$part ($fstype) -> $mnt"; return 0; }
      ;;
  esac

  log "attach: FAILED to mount /dev/$part (fstype=$fstype) -> $mnt"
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
    if ! mount --bind "$mnt" "$ch_mnt" 2>/dev/null; then
      log "attach[usb$slot]: chroot bind $mnt -> $ch_mnt failed"
      return 1
    fi
    log "attach[usb$slot]: chroot bind ok ($ch_mnt)"
  fi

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

detach_finish_slot() {
  slot=$1
  mnt=$(slot_mnt "$slot")
  ch_mnt=$(slot_ch_mnt "$slot")
  if mountpoint -q "$ch_mnt" 2>/dev/null; then
    umount "$ch_mnt" 2>/dev/null || umount -l "$ch_mnt" 2>/dev/null || true
    log "detach[usb$slot]: unmounted $ch_mnt"
  fi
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
  notify_slot "$slot" "umount $mnt" >/dev/null 2>&1 || true
  sleep 0.25
  sync
  detach_finish_slot "$slot"
}

detach_both_slots() {
  log "detach[usb1+usb2]: notifying rbp & single batched flush"
  notify_slot 1 "umount $MNT1" >/dev/null 2>&1 || true
  notify_slot 2 "umount $MNT2" >/dev/null 2>&1 || true
  sleep 0.25
  sync
  detach_finish_slot 1
  detach_finish_slot 2
}

write_state() {
  s1=$1; n1=$2; s2=$3; n2=$4; ej_cnt=$5; ejecting=$6
  rb1=0; rb2=0
  [ -n "$s1" ] && [ -f "$MNT1/PIONEER/rekordbox/export.pdb" ] && rb1=1
  [ -n "$s2" ] && [ -f "$MNT2/PIONEER/rekordbox/export.pdb" ] && rb2=1
  mounted=0
  [ -n "$s1" ] && mounted=$((mounted + 1))
  [ -n "$s2" ] && mounted=$((mounted + 1))
  tmp="$STATE_FILE.tmp.$$"
  cat > "$tmp" <<EOF
slot1=$s1
slot1_notified=$n1
slot1_rb=$rb1
slot2=$s2
slot2_notified=$n2
slot2_rb=$rb2
mounted=$mounted
ejected=$ej_cnt
ejecting=$ejecting
EOF
  mv -f "$tmp" "$STATE_FILE" 2>/dev/null || true
}

run() {
  log "=== usb-watch run: mode=$WATCH_MODE chroot=$CHROOT timeout_mode=$TIMEOUT_MODE poll=${POLL}s ==="
  cur1=""; notif1=0; fail1_ts=""; fail1_cnt=0
  cur2=""; notif2=0; fail2_ts=""; fail2_cnt=0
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

    # Handle physical Media Eject / CLI eject requests
    if [ -f "$EJECT_REQ" ]; then
      req=$(tr -d '\r\n ' < "$EJECT_REQ" 2>/dev/null)
      rm -f "$EJECT_REQ" 2>/dev/null || true
      [ -n "$req" ] || req="toggle"
      log "eject request received: '$req' (cur1='$cur1' cur2='$cur2')"
      write_state "$cur1" "$notif1" "$cur2" "$notif2" 0 1
      last_state_sig=""

      case "$req" in
        1)
          if [ -n "$cur1" ]; then
            detach_slot 1
            mark_ejected "$cur1"
            cur1=""; notif1=0
          fi
          ;;
        2)
          if [ -n "$cur2" ]; then
            detach_slot 2
            mark_ejected "$cur2"
            cur2=""; notif2=0
          fi
          ;;
        remount)
          : > "$EJECTED_FILE" 2>/dev/null || true
          fail1_ts=""; fail2_ts=""
          ;;
        cycle)
          # Rotate waiting 3rd+ drive (e.g. SD card) into slot 2 (or slot 1)
          if [ -n "$cur2" ]; then
            detach_slot 2
            mark_ejected "$cur2"
            cur2=""; notif2=0
          elif [ -n "$cur1" ]; then
            detach_slot 1
            mark_ejected "$cur1"
            cur1=""; notif1=0
          fi
          ;;
        all)
          if [ -n "$cur1" ] && [ -n "$cur2" ]; then
            detach_both_slots
            mark_ejected "$cur1"; mark_ejected "$cur2"
            cur1=""; notif1=0; cur2=""; notif2=0
          elif [ -n "$cur1" ]; then
            detach_slot 1; mark_ejected "$cur1"; cur1=""; notif1=0
          elif [ -n "$cur2" ]; then
            detach_slot 2; mark_ejected "$cur2"; cur2=""; notif2=0
          fi
          ;;
        toggle|*)
          if [ -n "$cur1" ] && [ -n "$cur2" ]; then
            detach_both_slots
            mark_ejected "$cur1"; mark_ejected "$cur2"
            cur1=""; notif1=0; cur2=""; notif2=0
            log "eject: all active drives safely unmounted (batched)"
          elif [ -n "$cur1" ] || [ -n "$cur2" ]; then
            if [ -n "$cur1" ]; then detach_slot 1; mark_ejected "$cur1"; cur1=""; notif1=0; fi
            if [ -n "$cur2" ]; then detach_slot 2; mark_ejected "$cur2"; cur2=""; notif2=0; fi
            log "eject: all active drives safely unmounted"
          else
            : > "$EJECTED_FILE" 2>/dev/null || true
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
        *) log "usb1: $cur1 unplugged"; detach_slot 1; cur1=""; notif1=0 ;;
      esac
    fi
    if [ -n "$cur2" ]; then
      case " $all_devs " in
        *" $cur2 "*) : ;;
        *) log "usb2: $cur2 unplugged"; detach_slot 2; cur2=""; notif2=0 ;;
      esac
    fi

    # Re-notify existing mounted slots if rbp restarted
    if [ -n "$rbp" ] && [ "$rbp" != "$last_rbp" ]; then
      sleep 1
      if [ -n "$cur1" ]; then notif1=0; fi
      if [ -n "$cur2" ]; then notif2=0; fi
      log "rbp restarted ($last_rbp -> $rbp), scheduling re-notify"
    fi

    # Only scan candidate drives when at least one slot is empty
    if [ -z "$cur1" ] || [ -z "$cur2" ]; then
      rb_cands=""
      other_cands=""
      for d in $all_devs; do
        [ "$d" = "$cur1" ] && continue
        [ "$d" = "$cur2" ] && continue
        is_ejected "$d" && continue
        if has_rekordbox_hint "$d"; then
          rb_cands="$rb_cands $d"
        else
          other_cands="$other_cands $d"
        fi
      done
      cands="$rb_cands $other_cands"

      # Fill empty slot 1
      if [ -z "$cur1" ]; then
        for d in $cands; do
          [ "$d" = "$cur2" ] && continue
          [ "$d" = "$fail1_ts" ] && continue
          log "attach[usb1]: trying $d (mode=$WATCH_MODE)"
          attach_slot 1 "$d"
          rc=$?
          if [ $rc -eq 0 ]; then
            cur1="$d"; notif1=1; fail1_ts=""
            break
          elif [ $rc -eq 2 ]; then
            cur1="$d"; notif1=0; fail1_ts=""
            break
          else
            fail1_ts="$d"
          fi
        done
      fi

      # Fill empty slot 2
      if [ -z "$cur2" ]; then
        for d in $cands; do
          [ "$d" = "$cur1" ] && continue
          [ "$d" = "$fail2_ts" ] && continue
          log "attach[usb2]: trying $d (mode=$WATCH_MODE)"
          attach_slot 2 "$d"
          rc=$?
          if [ $rc -eq 0 ]; then
            cur2="$d"; notif2=1; fail2_ts=""
            break
          elif [ $rc -eq 2 ]; then
            cur2="$d"; notif2=0; fail2_ts=""
            break
          else
            fail2_ts="$d"
          fi
        done
      fi
    fi

    # Retry pending FIFO notifications when rbp becomes ready
    if [ -n "$cur1" ] && [ "$notif1" -eq 0 ] && [ -n "$rbp" ]; then
      notify_slot 1 "mount $MNT1" && notif1=1
    fi
    if [ -n "$cur2" ] && [ "$notif2" -eq 0 ] && [ -n "$rbp" ]; then
      notify_slot 2 "mount $MNT2" && notif2=1
    fi

    ej_cnt=$(grep -c '.' "$EJECTED_FILE" 2>/dev/null || true)
    [ -n "$ej_cnt" ] || ej_cnt=0
    state_sig="${cur1}|${notif1}|${cur2}|${notif2}|${ej_cnt}"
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
  eject)   echo "${2:-all}" > "$EJECT_REQ"; echo "eject requested (${2:-all})" ;;
  remount) echo "remount" > "$EJECT_REQ"; echo "remount requested" ;;
  cycle)   echo "cycle" > "$EJECT_REQ"; echo "cycle requested" ;;
  *) echo "usage: $0 start|stop|status|eject [1|2|all]|remount|cycle"; exit 1 ;;
esac
