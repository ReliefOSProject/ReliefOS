# Consume pacman's C-locale PTY redraws. Keep errors and completed progress in
# the log, and flush bounded records for the GUI/TUI worker on every change.
BEGIN {
    RS = "[\r\n]"
    phase = 1
    name = transfer = total_transfer = "-"
    emit()
}

function emit(    record) {
    record = sprintf("@reliefos-package %u %u %u %u %u %u %u\t%s\t%s\t%s",
        phase, total, completed, download_total, downloaded, percent, download_percent,
        name, transfer, total_transfer)
    if (record != previous) { print record; fflush(); previous = record }
}

{
    # Cursor positioning for parallel downloads must never reach the log or UI.
    gsub(/\033\[[0-9;?]*[A-Za-z]/, "")
    sub(/^[[:space:]]+/, "")
    sub(/[[:space:]]+$/, "")
    if (!$0) next
    if ($0 == ":: Processing package changes...") {
        printf "%s", "" > marker
        close(marker)
        print "[arch-online] package downloads verified; starting installation"
        phase = 3
        name = transfer = "-"
        percent = 0
        download_percent = 100
        emit()
    }
    if (phase >= 3 && /^error:/) failed = 1
    if (match($0, /\][[:space:]]+([0-9]{1,3})%$/, progress) && progress[1] <= 100) {
        value = progress[1] + 0
        if (match($0, /^\([[:space:]]*([0-9]+)\/[[:space:]]*([0-9]+)\)[[:space:]]+(installing|upgrading|downgrading|reinstalling)[[:space:]]+([^[:space:]]+)/, package)) {
            if (package[1] > 0 && package[1] <= package[2] && package[2] <= 1000000) {
                phase = 3
                total = package[2] + 0
                completed = package[1] - (value < 100)
                percent = value
                name = package[4]
                emit()
            }
        } else if (phase < 3 && match($0, /^Total[[:space:]]+\([[:space:]]*([0-9]+)\/[[:space:]]*([0-9]+)\)[[:space:]]+/, count)) {
            if (count[1] <= count[2] && count[2] <= 1000000) {
                download_total = count[2] + 0
                downloaded = count[1] + 0
                have_total = 1
                if (value > download_percent) download_percent = value
                total_transfer = substr($0, RLENGTH + 1)
                sub(/[[:space:]]*\[.*$/, "", total_transfer)
                sub(/[[:space:]]+$/, "", total_transfer)
                emit()
            }
        } else if (phase < 3 && match($0, /^([^[:space:]()]+)[[:space:]]+/, file) && $0 !~ /^\(/) {
            phase = 1
            name = file[1]
            percent = value
            transfer = substr($0, RLENGTH + 1)
            sub(/[[:space:]]*\[.*$/, "", transfer)
            sub(/[[:space:]]+$/, "", transfer)
            # A one-package download has no Total progress bar.
            if (!have_total) {
                download_total = 1
                downloaded = (value == 100)
                download_percent = value
            }
            emit()
        } else if (phase < 3 && /^\(/) {
            phase = 2
            download_percent = 100
            emit()
        }
        if (value == 100) { print; fflush() }
        next
    }
    if ($0 == ":: Running post-transaction hooks..." && phase == 3) {
        phase = 4
        completed = total
        name = "-"
        percent = 100
        emit()
    }
    print
    fflush()
}

END { if (failed) exit 1 }
