# Consume pacman's C-locale PTY redraws and preserve completed lines and errors.
BEGIN {
    RS = "[\r\n]"
    phase = 1
    name = "-"
    emit()
}

function emit(    record) {
    record = sprintf("@reliefos-package %u %u %u %u\t%s", phase, total, completed, percent, name)
    if (record != previous) {
        print record
        fflush()
        previous = record
    }
}

{
    gsub(/\033\[[0-9;?]*[A-Za-z]/, "")
    sub(/^[[:space:]]+/, "")
    sub(/[[:space:]]+$/, "")
    if (!$0) next
    if (/^error:/) failed = 1
    if ($0 == ":: Processing package changes...") {
        phase = 2
        percent = 0
        emit()
    }
    if (match($0, /\][[:space:]]+([0-9]{1,3})%$/, progress) && progress[1] <= 100) {
        value = progress[1] + 0
        if (phase == 1 && /^\(.*\) checking package integrity/) {
            percent = value
            emit()
        } else if (phase == 2 &&
                   match($0, /^\([[:space:]]*([0-9]+)\/[[:space:]]*([0-9]+)\)[[:space:]]+installing[[:space:]]+([^[:space:]]+)/, package) &&
                   package[1] > 0 && package[1] <= package[2] && package[2] <= 1000000) {
            total = package[2] + 0
            completed = package[1] - (value < 100)
            percent = value
            name = package[3]
            emit()
        }
        if (value != 100) next
    }
    if ($0 == ":: Running post-transaction hooks..." && phase == 2) {
        phase = 3
        completed = total
        name = "-"
        percent = 100
        emit()
    }
    print
    fflush()
}

END { if (failed) exit 1 }
