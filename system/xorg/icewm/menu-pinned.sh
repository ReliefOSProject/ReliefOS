#!/bin/sh
# Emit IceWM menu entries in the session's message language.
case ${LC_ALL:-${LC_MESSAGES:-${LANG:-C}}} in
    ja|ja_*|ja.*|ja@*)
        terminal=端末 fileman=ファイルマネージャー calculator=電卓
        information=システム情報 settings=システム設定 updates=システム更新
        share=ファイル共有 about=バージョン情報 logout=ログアウト ;;
    zh|zh_*|zh.*|zh@*)
        terminal=终端 fileman=文件管理器 calculator=计算器
        information=系统信息 settings=系统设置 updates=系统更新
        share=手机互传 about=关于 logout=注销 ;;
    *)
        terminal=Terminal fileman='File Manager' calculator=Calculator
        information='System information' settings='System Settings' updates='System Updates'
        share='Phone File Sharing' about=About logout='Log out' ;;
esac
printf 'prog "%s" xterm sh /etc/reliefos/icewm/terminal.sh\n' "$terminal"
printf 'prog "%s" reliefos-fileman fileman\n' "$fileman"
command -v reliefhello >/dev/null 2>&1 &&
    printf '%s\n' 'prog "ReliefOS Hello" reliefos-reliefhello reliefhello'
printf 'prog "%s" reliefos-calc calc\n' "$calculator"
printf 'prog "%s" reliefos-osver osver\n' "$information"
command -v reliefshare >/dev/null 2>&1 &&
    printf 'prog "%s" reliefos-reliefshare reliefshare\n' "$share"
command -v reliefsettings >/dev/null 2>&1 &&
    printf 'prog "%s" reliefos-reliefsettings reliefsettings\n' "$settings"
command -v reliefpackages >/dev/null 2>&1 &&
    printf 'prog "%s" reliefos-reliefpackages reliefpackages --upgrade\n' "$updates"
printf '%s\n' 'includeprog icewm-menu-fdo --sep-before -d1400 -D1650 -S --limit-max-len=42' 'separator'
printf 'prog "%s" about st -T "%s" -g 62x12 -e sh /etc/reliefos/icewm/about.sh\n' "$about" "$about"
printf '%s\n' 'separator'
printf 'prog "%s" logout icesh logout\n' "$logout"
