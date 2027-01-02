#include "ui_menu.h"
#include "../dropped.h"
#include <stdio.h>
#include <string.h>

#define SET(field, ...) snprintf(v->field, sizeof v->field, __VA_ARGS__)

static void begin(UiView *v, UiKind kind, UiIcon icon, const char *title) {
    memset(v, 0, sizeof *v);
    v->kind = kind, v->icon = icon, v->progress = -1, v->number = -1;
    for (int i = 0; i < APP_PLAYERS; i++) v->player[i].colour = NIF_OWN_COLOUR;
    SET(title, "%s", title);
}

static void row(UiView *v, const char *label, const char *value) {
    if (v->rows == UI_ROWS_MAX) return;
    SET(row[v->rows].label, "%s", label);
    SET(row[v->rows].value, "%s", value);
    v->rows++;
}

static void button(UiView *v, int i, char key, const char *label, bool dim) {
    v->button[i].key = key, v->button[i].dim = dim;
    SET(button[i].label, "%s", label);
}

static void players(UiView *v, const NifLobby *l, uint8_t cpu_mask, int ping_ms, bool in_lobby) {
    for (int i = 0; i < APP_PLAYERS; i++) {
        const NifPlayer *p = &l->player[i];
        UiPlayer *u = &v->player[i];
        u->cpu = (cpu_mask >> i & 1) || (!in_lobby && !p->present); // in play nobody is waited for
        u->present = p->present && !u->cpu; // who dropped out keeps the name, in grey
        u->local = i == l->local_slot, u->starts = in_lobby && i == l->leader_slot;
        u->ping_ms = (int16_t)(u->local && ping_ms >= 0 ? ping_ms : p->ping_ms > 9999 ? 9999 : p->ping_ms);
        if (p->present) snprintf(u->tag, sizeof u->tag, "%s", p->tag);
    }
}

static void main_menu(UiView *v, const char *version, const char *update) {
    begin(v, UI_TITLE, UI_ICON_GAME, "");
    if (version) SET(title, "%.*s", (int)strcspn(version, ","), version); // without the build
    if (update) SET(help, "%s", update);
    row(v, "单人游戏", "");
    row(v, "多人游戏", "");
    row(v, "设置", "");
    button(v, 0, 'S', "退出", false);
}

static void multi(UiView *v) {
    begin(v, UI_ROWS, UI_ICON_ONLINE, "多人游戏");
    SET(text, "与远方的朋友一起玩，请选互联网联机。\n主机在附近时，请选本地联机。");
    row(v, "互联网联机", "");
    row(v, "本地联机", "");
    row(v, "返回", "");
}

static void local(UiView *v) {
    begin(v, UI_ROWS, UI_ICON_ONLINE, "本地联机");
    SET(text, "请开启无线通信。\n由一名玩家创建房间，其他玩家加入。");
    row(v, "创建房间", "");
    row(v, "加入房间", "");
    row(v, "返回", "");
}

static void nearby(UiView *v, const Menu *m) {
    char value[sizeof v->row[0].value];
    begin(v, UI_ROWS, UI_ICON_ONLINE, "附近的房间");
    for (int i = 0; i < m->nears; i++) {
        row(v, m->near[i].tag, menu_near_value(&m->near[i], value, sizeof value));
        v->row[i].name = true;
        v->row[i].dim = m->near[i].fit != NIF_NEAR_FITS;
    }
    row(v, "返回", "");
    menu_near_text(m, v->text, sizeof v->text);
}

static void connecting(UiView *v, const Menu *m, const Config *cfg) {
    begin(v, UI_WINDOW, UI_ICON_ONLINE, "正在连接");
    if (m->way == NIF_LOCAL_HOST) SET(text, "正在创建房间...");
    else if (m->way == NIF_LOCAL_JOIN) SET(text, "正在加入 %s 的房间...", m->near_tag);
    else SET(text, "正在查找 %s...", cfg->server);
    button(v, 0, 'B', "取消", false);
}

static void online(UiView *v, const Config *cfg) {
    begin(v, UI_ROWS, UI_ICON_ONLINE, "互联网联机");
    SET(text, "请输入服务器地址，例如 203.0.113.5。\n如需指定端口，请在地址后加 :端口号。");
    row(v, cfg->server[0] ? "加入" : "输入地址", cfg->server);
    if (cfg->server[0]) row(v, "修改地址", "");
    row(v, "返回", "");
}

static void save_row(UiView *v, const char *name, const SaveEntry *e) { // e NULL: not a save
    char value[sizeof v->row[0].value] = "";
    if (e && e->damaged) snprintf(value, sizeof value, "已损坏");
    else if (e) snprintf(value, sizeof value, "%d%%", e->percent);
    row(v, name, value);
    v->row[v->rows - 1].name = e != NULL;
}

// The same about a save wherever it is: the box and the bar stay in their place from page to page.
static void save_text(UiView *v, const SaveEntry *e, bool played) { // played: also when and by whom
    char line[24 + sizeof e->who + 24] = "";
    if (!e) return;
    if (e->damaged) {
        SET(text, "%s\f此存档已损坏。", e->name);
        return;
    }
    if (played) {
        char date[24];
        menu_date(e->when, date, sizeof date);
        const char *with = date[0] ? " 队友: " : "队友: ";
        snprintf(line, sizeof line, "%s%s%s", date, e->who[0] ? with : "", e->who);
        if (e->who[0] && !ui_fits(line))
            snprintf(line, sizeof line, "%s%s%.*s 等人", date, with, (int)strcspn(e->who, ","), e->who);
        if (!ui_fits(line)) snprintf(line, sizeof line, "%s", date);
    }
    SET(text, "%s\f宝箱: %d/%d\n镜子碎片: %d/%d%s%s", e->name, e->chests, KATAM_CHESTS, e->shards, KATAM_SHARDS, line[0] ? "\f" : "", line);
    v->progress = e->percent;
}

static void saves(UiView *v, const Menu *m) {
    begin(v, UI_ROWS, UI_ICON_GAME, "存档");
    button(v, 0, 'X', "编辑", !menu_save(m, m->cursor));
    button(v, 1, 'B', "返回", false);
    if (!m->list) return; // for a moment
    for (int i = m->first; i <= m->list->count && v->rows < MENU_LIST_ROWS; i++) save_row(v, i ? m->list->entry[i - 1].name : "新建存档", menu_save(m, i));
    v->row[0].dim = !m->first && (m->list->unreadable || !m->list->next_id);
    v->first = m->first, v->total = 1 + m->list->count;
    save_text(v, menu_save(m, m->cursor), true);
    if (m->list->unreadable) SET(alert, "无法读取 SD 卡。");
    else if (m->list->incomplete) SET(alert, "SD 卡已满，部分存档未显示。");
}

static void save_edit(UiView *v, const Menu *m) {
    const SaveEntry *e = menu_save_by(m, m->save_edit);
    begin(v, UI_ROWS, UI_ICON_GAME, "编辑存档");
    row(v, "重命名", "");
    row(v, "复制", "");
    row(v, "删除", "");
    row(v, "返回", "");
    v->row[1].dim = !e || e->damaged;
    v->row[0].dim = v->row[1].dim || m->saves_for == SAVES_LOBBY; // no keyboard while a session is open
    save_text(v, e, true);
    if (!m->ask_delete || !e) return;
    char line[sizeof v->question.line];
    if (e->damaged) snprintf(line, sizeof line, "%s", e->name);
    else snprintf(line, sizeof line, "%s, %d%%", e->name, e->percent);
    ui_ask(v, "确定永久删除此存档吗？", line, "是", "否", m->ask_cursor);
}

static void lobby(UiView *v, const Menu *m, const UiState *s) {
    const NifLobby *l = s->lobby;
    bool starting = s->net == NIF_STARTING, unchosen = m->host && !m->save_id;
    begin(v, UI_LOBBY, UI_ICON_ONLINE, "联机大厅");
    players(v, l, 0, -1, true);
    if (starting) SET(help, "正在加载"), v->progress = l->start_percent;
    else if (l->can_start && unchosen) SET(help, "请选择存档");
    else if (l->can_start) SET(help, "可以开始游戏了");
    else if (l->leader_slot >= 0 && l->leader_slot == l->local_slot) SET(help, "等待玩家加入");
    else if (l->leader_slot >= 0) SET(help, "等待 %s 开始游戏", l->player[l->leader_slot].tag);
    if (m->host) {
        const SaveEntry *e = menu_chosen(m);
        save_row(v, e ? e->name : unchosen ? "选择存档" : "新建存档", e);
    }
    button(v, 0, 'S', "开始", !l->can_start || starting);
    button(v, 1, 'B', "离开", false);
    button(v, 2, 'E', "收藏室", !m->room || starting);
    if (m->ask_leave) ui_ask(v, "要离开大厅吗？", "所有玩家都将离开大厅。", "是", "否", m->ask_cursor);
}

static void settings(UiView *v, const UiState *s) {
    const Config *cfg = s->cfg;
    begin(v, UI_ROWS, UI_ICON_SETTINGS, "设置");
    row(v, "昵称", cfg->tag[0] ? cfg->tag : "未设置");
    row(v, "画面尺寸", picture_name[cfg->picture]);
    row(v, "按键设置", "");
    row(v, "调试", cfg->mac_link ? "开" : "关");
    row(v, "速度测试", "");
    row(v, "制作人员", "");
    button(v, 0, 'B', "返回", false);
    SET(help, "%s", s->version ? s->version : "");
}

static const char sign[] = "ABES><^vRLXY\0\0Zz"; // of the 3DS buttons, by the number of their bit

static void buttons(UiView *v, const Menu *m, const Config *cfg) {
    static const char *const action[GAME_BUTTONS] = {
        "跳跃", "吸入／攻击", "丢弃能力", "暂停", "向右", "向左", "向上", "向下", "呼叫伙伴", "传送之星"
    };
    begin(v, UI_ROWS, UI_ICON_SETTINGS, "按键设置");
    for (int i = m->first; i < GAME_BUTTONS && v->rows < MENU_LIST_ROWS; i++) {
        const int which = buttons_in_row(i);
        row(v, action[which], "");
        v->row[v->rows - 1].key = m->choosing && i == m->cursor ? '?' : sign[cfg->button[which]];
    }
    v->first = m->first, v->total = GAME_BUTTONS;
    if (m->choosing) {
        SET(text, "请按下要使用的按键。\n触摸下屏可取消。");
        button(v, 0, 0, "取消", false);
        return;
    }
    button(v, 0, 'X', "恢复默认", buttons_are_default(cfg->button));
    button(v, 1, 'B', "返回", false);
}

// Whose work this is built on. Also in romfs/about.txt.
static const char ui_credits[] = "反编译: jiang 和其他贡献者\n"
                          "katam-port: sh1ftmaker\n"
                          "3DS 移植: nyannurs 和 Claude\n"
                          "工具: devkitARM, libctru, citro2d\n"
                          "本项目与任天堂及 HAL 研究所无关。";

// Keep the diagnostic backend's status strings independent of the menu language.
const char *ui_status_text(const char *status) {
    if (!status) return "";
    static const struct { const char *status, *text; } messages[] = {
        {"You have different versions.", "双方版本不同，请使用相同的游戏版本。"},
        {"The server has a different version.", "服务器版本不匹配。"},
        {"You have different ROMs.", "双方使用的 ROM 不同。"},
        {"The game is full.", "房间已满。"},
        {"The game has already started.", "游戏已经开始。"},
        {"This name isn't allowed.", "此昵称不可用。"},
        {"The host's save is damaged.", "房主的存档已损坏。"},
        {"The server was closed.", "服务器已关闭。"},
        {"Connection lost.", "连接已断开。"},
        {"Your connection was too slow.", "网络连接速度过慢。"},
        {"The server was restarted.", "服务器已重启。"},
        {"The host ended the game.", "房主结束了游戏。"},
        {"You're the host now.", "你现在是房主。"},
        {"The other players left.", "其他玩家已离开。"},
        {"Another player is the host now.", "房主已变更。"},
        {"Couldn't start the game.", "无法开始游戏。"},
        {"No answer from the host.", "房主没有响应。"},
        {"No answer from the server.", "服务器没有响应。"},
        {"The game is out of sync.", "游戏不同步。"},
        {"Not enough memory. Restart the console.", "内存不足，请重启主机。"},
        {"Leave the game first.", "请先退出游戏。"},
        {"Can't connect. Check your Wi-Fi.", "连接失败，请检查 Wi-Fi。"},
        {"No internet.", "未连接互联网。"},
        {"Can't use the Wi-Fi. Restart the console.", "无法使用 Wi-Fi，请重启主机。"},
        {"Enter it like 203.0.113.5.", "请按此格式输入地址: 203.0.113.5"},
        {"The port goes up to 65535.", "端口号不能超过 65535。"},
        {"That address can't be right.", "地址无效，请检查后重试。"},
        {"Enter a name.", "请输入名称。"},
        {"Up to 12 characters.", "最多输入 12 个字符。"},
        {"Up to 4 Chinese characters or 12 English characters.", "最多 4 个汉字或 12 个英文字符。"},
        {"Up to 16 characters.", "最多输入 16 个字符。"},
        {"No spaces at the start or end.", "开头和结尾不能有空格。"},
        {"Only letters, numbers and - _ .", "请使用英文字母、数字或 - _ ."},
        {"Only letters, numbers, Chinese characters and - _ .", "请使用英文字母、数字、常用汉字或 - _ ."},
        {"This Chinese character is not supported.", "不支持这个汉字，请换一个常用字。"},
        {"Only letters, numbers and - _ . , ! ? ' & + ( )", "请使用英文字母、数字或以下符号:\n- _ . , ! ? ' & + ( )"},
        {"Can't use local wireless. Is it switched on?", "无法使用本地联机，请检查无线开关。"},
        {"Can't look for games.", "无法搜索附近的房间。"},
        {"Can't open the game.", "无法创建房间。"},
        {"Can't reach the host. Move closer.", "无法连接房主，请靠近对方。"},
        {"The host is gone or too far away.", "房主已离开或距离过远。"},
        {"Still disconnecting. Try again.", "正在断开连接，请稍后重试。"},
        {"That game is gone.", "该房间已不存在。"},
        {"No local play in this version.", "此版本不支持本地联机。"},
        {"No online play in this version.", "此版本不支持互联网联机。"},
        {"You have different versions. Both need the same one.", "版本不一致，请使用同一版本。"},
        {"No other console found. Start the test on both.", "未找到其他主机，请在两台主机上同时开始测试。"},
        {"The consoles couldn't reconnect.", "两台主机无法重新连接。"},
        {"The other console stopped answering.", "对方主机没有响应。"},
        {"The wireless stopped answering. Restart the console.", "无线通信无响应，请重启主机。"},
        {"Looking for the other console...\n\nStart the test there too.", "正在搜索另一台主机...\n\n请在对方主机上也开始测试。"},
        {"Reconnecting...", "正在重新连接..."},
        {"Now look at the other console.", "请查看另一台主机。"},
        {"Done.", "测试完成。"}, {"Cancelled.", "已取消。"}, {"Finishing...", "正在完成测试..."},
        {"The speed test is already running.", "速度测试已在运行。"},
        {"Leave the online game first.", "请先退出联机游戏。"},
        {"The speed test needs the ROM.", "速度测试需要游戏 ROM。"},
        {"Off", ""}, // the row says so already
        {"Not paired. Looking again...", "未配对，正在重新搜索..."},
        {"Pairing failed. Trying again...", "配对失败，正在重试..."},
        {"Can't pair: no secure random numbers.", "无法生成安全随机数，不能配对。"},
        {"Looking for a computer...", "正在搜索电脑..."},
        {"Computer found. Pairing...", "已找到电脑，正在配对..."},
        {"Does the computer show the same number?", "电脑上显示的数字相同吗？"},
        {"Looking for your computer...", "正在搜索已配对的电脑..."},
        {"Connected to your computer.", "已连接到电脑。"},
        {"The computer doesn't know this console. Forget it here and pair again.", "电脑无法识别本机。\n请解除配对后重新配对。"},
        {"Paused while you play online.", "联机游戏期间暂停调试连接。"},
    };
    for (size_t i = 0; i < sizeof messages / sizeof messages[0]; i++)
        if (!strcmp(status, messages[i].status)) return messages[i].text;
    return status;
}

// Keep the network backend and its diagnostics in their original language.
// Format into the view itself: more than one message can be visible at once.
static void status_into(char *out, size_t size, const char *s) {
    static const char host[] = " is the host now.";
    static const char *const refused[] = {"The server refused the connection", "The other console refused the connection"};
    size_t len = strlen(s);
    if (len > sizeof host - 1 && len <= NAMETAG_MAX + sizeof host - 1 &&
        !strcmp(s + len - (sizeof host - 1), host)) {
        snprintf(out, size, "%.*s 现在是房主。", (int)(len - (sizeof host - 1)), s);
        return;
    }
    for (int i = 0; i < 2; i++) {
        size_t n = strlen(refused[i]);
        if (strncmp(s, refused[i], n)) continue;
        const char *why = s+n;
        if (strcmp(why, ".") && strncmp(why, ": ", 2)) continue;
        snprintf(out, size, "%s拒绝了连接%s%s", i ? "对方主机" : "服务器", *why == ':' ? ": " : "。",
                 *why == ':' ? ui_status_text(why+2) : "");
        return;
    }
    // uds_link appends a space and a parenthesised eight-digit result code.
    if (len > 11 && len < 128 && s[len-11] == ' ' && s[len-10] == '(' && s[len-1] == ')' &&
        strspn(s+len-9, "0123456789abcdefABCDEF") == 8) {
        char reason[128];
        memcpy(reason, s, len-11);
        reason[len-11] = 0;
        snprintf(out, size, "%s%s", ui_status_text(reason), s+len-11);
        return;
    }
    snprintf(out, size, "%s", ui_status_text(s));
}

static void debug_link(UiView *v, const UiState *s) {
    begin(v, UI_ROWS, UI_ICON_SETTINGS, "调试");
    row(v, "调试连接", s->cfg->mac_link ? "开" : "关");
    if (s->cfg->mac_link) row(v, "解除配对", "");
    row(v, "无线测试", "");
    row(v, "返回", "");
    SET(text, "%s", ui_status_text(s->link));
}

void ui_from_menu(UiView *v, const Menu *m, const UiState *s) {
    int cursor = m->cursor;
    if (s->number >= 0) {
        begin(v, UI_NUMBER, UI_ICON_NOTICE, "配对");
        v->number = s->number;
        SET(text, "电脑上显示的数字相同吗？");
        button(v, 0, 'A', "是", s->number_early);
        button(v, 1, 'B', "否", s->number_early);
        return;
    }
    switch (m->screen) {
    case SCR_MAIN: case SCR_GAME: main_menu(v, s->version, s->update); break;
    case SCR_MULTI: multi(v); break;
    case SCR_ONLINE: online(v, s->cfg); break;
    case SCR_LOCAL: local(v); break;
    case SCR_NEAR: nearby(v, m); break;
    case SCR_CONNECTING: connecting(v, m, s->cfg); break;
    case SCR_LOBBY: case SCR_ROOM: lobby(v, m, s); cursor = 0; break;
    case SCR_SETTINGS: settings(v, s); break;
    case SCR_BUTTONS: buttons(v, m, s->cfg); cursor -= m->first; break;
    case SCR_LINK: debug_link(v, s); break;
    case SCR_FORGET:
        begin(v, UI_ASK, UI_ICON_SETTINGS, "调试");
        SET(text, "要与这台电脑解除配对吗？");
        button(v, 0, 'A', "解除", false);
        button(v, 1, 'B', "保留", false);
        break;
    case SCR_CREDITS:
        begin(v, UI_WINDOW, UI_ICON_SETTINGS, "制作人员");
        SET(text, "%s", ui_credits);
        button(v, 0, 'B', "返回", false);
        break;
    case SCR_SAVES: saves(v, m); cursor -= m->first; break;
    case SCR_SAVE_EDIT: save_edit(v, m); break;
    case SCR_MESSAGE:
        begin(v, UI_WINDOW, UI_ICON_NOTICE, "提示");
        status_into(v->text, sizeof v->text, m->message);
        button(v, 0, 'A', "确定", false);
        break;
    }
    v->cursor = cursor;
    if (s->alert) status_into(v->alert, sizeof v->alert, s->alert);
}

void ui_page(UiView *v, const char *title, const char *text, const char *a, const char *b) {
    begin(v, UI_WINDOW, UI_ICON_NOTICE, title);
    status_into(v->text, sizeof v->text, text ? text : "");
    if (a) button(v, 0, 'A', a, false);
    if (b) button(v, a ? 1 : 0, 'B', b, false);
}

void ui_black(UiView *v, int busy) {
    begin(v, UI_BLACK, UI_ICON_GAME, "");
    v->progress = busy;
}

void ui_ask(UiView *v, const char *text, const char *line, const char *yes, const char *no, int cursor) {
    v->ask = true;
    v->question.cursor = cursor;
    SET(question.text, "%s", text);
    SET(question.line, "%s", line);
    SET(question.answer[0].label, "%s", yes);
    SET(question.answer[1].label, "%s", no);
}

// What leaving means, in one line. The save may get another design: then only this changes.
static const char *leaving(const UiOver *o) {
    const uint8_t here = o->lobby ? people_here(o->lobby, o->cpu_mask) : 0;
    if (!(here & (here - 1))) return "未保存的进度将丢失。"; // nobody else plays
    return o->hosting ? "所有玩家的游戏都将结束。" : o->saving ? "其他玩家可继续，但无法保存。" : "电脑将接管你的卡比。";
}

#define LEAVE_QUESTION "要退出当前游戏吗？"

void ui_over(UiView *v, const UiOver *o) {
    begin(v, UI_OVER, UI_ICON_NOTICE, "");
    ui_ask(v, LEAVE_QUESTION, leaving(o), "是", "否", o->cursor);
    v->ask = o->ask;
    const bool say = o->notice && *o->notice; // that the game stands still is on the top screen, too
    if (o->waiting < 0 && !say) SET(below, "正在重新连接...");
    if (o->waiting > 0 && !say && o->lobby) {
        const int i = o->waiting - 1;
        SET(before, "正在等待");
        SET(player[i].tag, "%s", o->lobby->player[i].tag);
        v->player[i].colour = o->lobby->player[i].colour;
        SET(news[i], "...");
    }
    if (!say) return;
    if (o->trouble) status_into(v->alert, sizeof v->alert, o->notice);
    else if (!o->dropped) status_into(v->below, sizeof v->below, o->notice);
    for (int i = 0; i < APP_PLAYERS && o->dropped && o->lobby; i++) {
        const NifPlayer *p = &o->lobby->player[i];
        if (!(o->dropped >> i & 1)) continue;
        SET(player[i].tag, "%s", p->tag);
        v->player[i].colour = p->colour;
        SET(news[i], "%s", p->gone == NIF_LEFT ? "已离开。" : "已掉线。");
    }
}

void ui_leave(UiView *v, const UiOver *o) {
    begin(v, UI_PLAY, UI_ICON_NOTICE, "");
    if (o->lobby) players(v, o->lobby, o->cpu_mask, -1, false);
    SET(below, LEAVE_QUESTION "\n%s", leaving(o));
    button(v, 0, 0, "是", false);
    button(v, 1, 0, "否", false);
}

void ui_players(UiView *v, const NifLobby *l, uint8_t cpu_mask, int ping_ms, const char *report, const char *hints, const char *alert) {
    begin(v, UI_PLAY, UI_ICON_ONLINE, "");
    if (l) players(v, l, cpu_mask, ping_ms, false);
    button(v, 0, 0, report ? report : "报告问题", report != NULL);
    button(v, 1, 0, "退出游戏", false);
    if (hints) SET(below, "%s", hints);
    if (alert) status_into(v->alert, sizeof v->alert, alert);
}

void ui_room(UiView *v, const NifLobby *l, int back, const char *alert) {
    begin(v, UI_PLAY, UI_ICON_ONLINE, "");
    players(v, l, 0, -1, true);
    button(v, 0, sign[back], "返回", false);
    if (alert) status_into(v->alert, sizeof v->alert, alert);
}

unsigned ui_keys(const UiView *v, int tapped, Menu *m) {
    if (v->ask) { // delete a save?
        if (tapped == UI_BUTTON) m->ask_cursor = 0;
        return tapped == UI_BUTTON ? MK_A : tapped == UI_BUTTON + 1 || tapped == UI_BESIDE ? MK_B : 0;
    }
    if (m->choosing && v->kind == UI_ROWS) return tapped == UI_NOTHING ? 0 : MK_TAP; // any tap cancels
    if (tapped >= UI_BUTTON && tapped < UI_BUTTON + UI_BUTTONS) {
        char key = v->button[tapped - UI_BUTTON].key;
        return key == 'A' ? MK_A : key == 'B' ? MK_B : key == 'S' ? MK_START : key == 'X' ? MK_X : key == 'E' ? MK_SELECT : 0;
    }
    if (tapped < UI_ROW || tapped >= UI_ROW + v->rows) return 0;
    if (m->screen == SCR_SAVES && m->cursor != m->first + tapped - UI_ROW) { // the first tap chooses, the second one plays
        m->cursor = m->first + tapped - UI_ROW;
        return MK_TAP;
    }
    if (m->screen == SCR_SAVES) return MK_A;
    m->cursor = tapped - UI_ROW + (m->screen == SCR_BUTTONS ? m->first : 0);
    m->near_chosen = true;
    return MK_A;
}
