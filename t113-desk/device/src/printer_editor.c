#include "desk_printer_editor.h"
#include "desk_printers.h"
#include "key_grid.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum Field { NAME, ADDRESS, SERIAL, SECRET, FIELD_COUNT, FORM = -1 };
enum Keyboard { LOWER, UPPER, NUMERIC, SYMBOLS };

typedef struct PrinterEditor {
    struct PrinterEditor *parent;
    int cloud_available;
    char name[97], address[257], serial[65], secret[257], id[65];
    char notice[DESK_ERR];
    int kind, field, keyboard, allow_control, has_secret, quick;
    int enabled, developer_mode, poll_seconds;
    int cloud, region, remember, step, waiting, exit_confirm, hide_error, last_logged;
    uint64_t last_code;
} PrinterEditor;

static const char *const kinds[] = {"bambu", "moonraker", "octoprint"};
static const char *const kind_labels[] = {"拓竹", "Klipper", "OctoPrint"};

static void wipe(void *memory, size_t length) {
    volatile unsigned char *bytes = memory;
    while (length--) *bytes++ = 0;
}

void desk_printer_editor_close(Desk *d) {
    PrinterEditor *editor = d->printer_editor;
    while(editor){
        PrinterEditor *parent=editor->parent;
        wipe(editor,sizeof(*editor));
        free(editor);
        editor=parent;
    }
    d->printer_editor = NULL;
    d->home.option = 0;
}

int desk_printer_editor_cloud(Desk *d){
    PrinterEditor *e=d->printer_editor;
    return e&&e->cloud;
}
static int cloud_editor_action(Desk *d, PrinterEditor *e, const char *id, char *error);
static char *field_value(PrinterEditor *editor, int field, size_t *capacity) {
    switch (field) {
    case NAME: *capacity = sizeof(editor->name); return editor->name;
    case ADDRESS: *capacity = sizeof(editor->address); return editor->address;
    case SERIAL: *capacity = sizeof(editor->serial); return editor->serial;
    default: *capacity = sizeof(editor->secret); return editor->secret;
    }
}

static const char *field_title(const PrinterEditor *editor, int field) {
    const char *titles[] = {"名称", "局域网地址", "设备序列号", "访问码"};
    return field == SECRET && editor->kind != 0 ? "API 密钥" : titles[field];
}

static void select_field(Desk *d, PrinterEditor *editor, int field) {
    editor->field = field;
    editor->keyboard = field == ADDRESS ? NUMERIC : field == SERIAL ? UPPER : LOWER;
    /* The first keyboard key follows Back. Keep wheel entry on editable content. */
    d->home.option = field == FORM ? 0 : 1;
}

static void return_to_form(Desk *d, PrinterEditor *editor) {
    int field = editor->field;
    editor->quick = 0;
    select_field(d, editor, FORM);
    if (field >= NAME && field < FIELD_COUNT) {
        d->home.option = 4 + field;
        if (editor->kind != 0 && field > SERIAL) d->home.option--;
    }
}

int desk_printer_editor_open(Desk *d, const cJSON *action, char *error) {
    cJSON *snapshot = desk_printers_snapshot(d);
    if (!dj_bool(snapshot, "available", 0)) {
        cJSON_Delete(snapshot);
        snprintf(error, DESK_ERR, "打印机服务不可用");
        return 0;
    }
    const char *type = dj_str(action, "type", "");
    int edit = !strcmp(type, "edit.open");
    int is_cloud = !strcmp(type,"cloud.open");
    int manual = is_cloud || !strcmp(type, "manual.open");
    const cJSON *profile = NULL;
    int has_secret = 0;
    if (!manual) {
        const char *id = dj_str(action, edit ? "printerId" : "candidateId", "");
        cJSON *entries = dj_get(snapshot, edit ? "printers" : "candidates"), *entry;
        cJSON_ArrayForEach(entry, entries) {
            const cJSON *candidate = edit ? dj_get(entry, "profile") : entry;
            if (*id && !strcmp(dj_str(candidate, "id", ""), id)) {
                profile = candidate;
                has_secret = edit && dj_bool(entry, "secretConfigured", 0);
                break;
            }
        }
        if (!profile) {
            cJSON_Delete(snapshot);
            snprintf(error, DESK_ERR, "找不到这台打印机，请重新扫描");
            return 0;
        }
    }
    PrinterEditor *editor = calloc(1, sizeof(*editor));
    if (!editor) {
        cJSON_Delete(snapshot);
        snprintf(error, DESK_ERR, "无法打开连接设置");
        return 0;
    }
    const char *kind = dj_str(profile, "kind", "");
    for (int i = 0; i < 3; i++) if (!strcmp(kind, kinds[i])) editor->kind = i;
    snprintf(editor->name, sizeof(editor->name), "%s", dj_str(profile, "name", ""));
    snprintf(editor->address, sizeof(editor->address), "%s", dj_str(profile, "address", ""));
    snprintf(editor->serial, sizeof(editor->serial), "%s", dj_str(profile, "serial", ""));
    if (edit) snprintf(editor->id, sizeof(editor->id), "%s", dj_str(profile, "id", ""));
    editor->cloud=is_cloud;
    if(!edit&&!is_cloud){
        cJSON *v=desk_cloud_view(d);
        editor->cloud_available=dj_bool(v,"available",0);
        cJSON_Delete(v);
    }
    editor->remember=is_cloud;
    editor->has_secret = has_secret;
    editor->allow_control = edit && dj_bool(profile, "allowControl", 0);
    editor->enabled = dj_bool(profile, "enabled", 1);
    editor->developer_mode = dj_bool(profile, "developerMode", 0);
    editor->poll_seconds = (int)dj_num(profile, "pollIntervalSeconds", 5);
    editor->quick = !manual && !edit && editor->kind != 1 && *editor->address &&
        (editor->kind != 0 || *editor->serial);
    cJSON_Delete(snapshot);
    if(is_cloud&&d->printer_editor){
        editor->parent=d->printer_editor;
        wipe(editor->parent->secret,sizeof(editor->parent->secret));
    }else desk_printer_editor_close(d);
    d->printer_editor = editor;
    select_field(d, editor, editor->quick ? SECRET : FORM);
    if(is_cloud){
        cJSON *v=desk_cloud_view(d);
        editor->last_code=(uint64_t)dj_num(v,"codeAt",0);editor->last_logged=dj_bool(v,"loggedIn",0);
        editor->hide_error=!editor->last_logged;d->home.option=editor->last_logged?0:1;
        cJSON_Delete(v);
    }
    d->focused = 1;
    d->home.detail_revision++;
    return desk_render(d, error);
}

static int submit(Desk *d, PrinterEditor *editor) {
    if (!*editor->address) {
        select_field(d, editor, ADDRESS);
        snprintf(editor->notice, sizeof(editor->notice), "请输入局域网地址");
        return 0;
    }
    if (editor->kind == 0 && !*editor->serial) {
        select_field(d, editor, SERIAL);
        snprintf(editor->notice, sizeof(editor->notice), "请输入设备序列号");
        return 0;
    }
    if (editor->kind != 1 && !editor->has_secret && !*editor->secret) {
        select_field(d, editor, SECRET);
        snprintf(editor->notice, sizeof(editor->notice), "请输入%s", field_title(editor, SECRET));
        return 0;
    }
    cJSON *request = cJSON_CreateObject(), *profile = cJSON_CreateObject();
    cJSON_AddStringToObject(request, "type", "pair");
    cJSON *credential = cJSON_AddStringToObject(request, "secret", editor->secret);
    cJSON_AddItemToObject(request, "profile", profile);
    cJSON_AddStringToObject(profile, "id", editor->id);
    cJSON_AddStringToObject(profile, "kind", kinds[editor->kind]);
    cJSON_AddStringToObject(profile, "name", *editor->name ? editor->name : kind_labels[editor->kind]);
    cJSON_AddStringToObject(profile, "address", editor->address);
    cJSON_AddStringToObject(profile, "serial", editor->kind == 0 ? editor->serial : "");
    cJSON_AddBoolToObject(profile, "allowControl", editor->allow_control);
    cJSON_AddBoolToObject(profile, "enabled", editor->enabled);
    cJSON_AddBoolToObject(profile, "developerMode", editor->kind == 0 && editor->developer_mode);
    cJSON_AddNumberToObject(profile, "pollIntervalSeconds", editor->poll_seconds);
    int status = desk_printers_action(d, request, editor->notice);
    if (credential && credential->valuestring) wipe(credential->valuestring, strlen(credential->valuestring));
    cJSON_Delete(request);
    if (status == 200 || status == 202) {
        desk_printer_editor_close(d);
        return 1;
    }
    editor->quick = 0;
    select_field(d, editor, FORM);
    return 0;
}

int desk_printer_editor_action(Desk *d, const char *id, char *error) {
    PrinterEditor *editor = d->printer_editor;
    if (!editor) return 0;
    if(editor->cloud)return cloud_editor_action(d,editor,id,error);
    if(!strcmp(id,"cloud-open")&&editor->cloud_available&&editor->kind==0&&
       (editor->field==FORM||editor->quick)){
        cJSON *open=cJSON_CreateObject();cJSON_AddStringToObject(open,"type","cloud.open");
        int ok=desk_printer_editor_open(d,open,error);cJSON_Delete(open);return ok;
    }
    editor->notice[0] = 0;
    if (!strcmp(id, "back")) {
        if (editor->field == FORM) desk_printer_editor_close(d);
        else return_to_form(d, editor);
    } else if (!strcmp(id, "done")) {
        return_to_form(d, editor);
    } else if (!strcmp(id, "connect")) {
        submit(d, editor);
    } else if (!strcmp(id, "control")) {
        editor->allow_control = !editor->allow_control;
    } else if (!strncmp(id, "kind-", 5) && id[5] >= '0' && id[5] <= '2' && !id[6]) {
        int kind = id[5] - '0';
        if (editor->kind != kind) {
            wipe(editor->secret, sizeof(editor->secret));
            editor->has_secret = 0;
            editor->kind = kind;
        }
    } else if (!strncmp(id, "field-", 6) && id[6] >= '0' && id[6] < '0' + FIELD_COUNT && !id[7]) {
        select_field(d, editor, id[6] - '0');
    } else if (!strcmp(id, "letters")) {
        editor->keyboard = (editor->keyboard == LOWER || editor->keyboard == SYMBOLS) ? UPPER : LOWER;
        d->home.option = 1;
    } else if (!strcmp(id, "address-pad") && editor->field==ADDRESS) {
        editor->keyboard=NUMERIC;d->home.option=1;
    } else if (!strcmp(id, "symbols")) {
        editor->keyboard = editor->keyboard == SYMBOLS ? (editor->field == ADDRESS ? NUMERIC : LOWER) : SYMBOLS;
        d->home.option = 1;
    } else if (editor->field != FORM) {
        size_t capacity;
        char *value = field_value(editor, editor->field, &capacity);
        size_t length = strlen(value);
        if (!strcmp(id, "erase") && length) {
            size_t end = length - 1;
            while (end && (value[end] & 0xc0) == 0x80) end--;
            memset(value + end, 0, length - end);
        } else if (!strncmp(id, "key-", 4) || !strcmp(id, "space")) {
            unsigned char key = ' ';
            if (strcmp(id, "space")) {
                char *end = NULL;
                long code = strtol(id + 4, &end, 16);
                if (*end || code < 33 || code > 126) return 0;
                key = (unsigned char)code;
            }
            if (length + 1 >= capacity) {
                snprintf(editor->notice, sizeof(editor->notice), "此字段已达到长度上限");
                d->home.detail_revision++;
                return desk_render(d, error);
            }
            value[length] = (char)key;
            value[length + 1] = 0;
        }
    }
    d->home.detail_revision++;
    return desk_render(d, error);
}

typedef struct {
    cJSON *nodes, *actions;
    double sx, sy, scale;
    const char *background, *panel, *surface, *focus, *text, *muted, *primary, *on_primary;
} EditorScene;

static void geometry(cJSON *node, const EditorScene *ui, double x, double y, double w, double h) {
    cJSON_AddNumberToObject(node, "x", x * ui->sx);
    cJSON_AddNumberToObject(node, "y", y * ui->sy);
    cJSON_AddNumberToObject(node, "width", w * ui->sx);
    cJSON_AddNumberToObject(node, "height", h * ui->sy);
}

static cJSON *node(EditorScene *ui, const char *id, const char *kind, const char *color,
                   double x, double y, double w, double h) {
    cJSON *shape = cJSON_CreateObject();
    geometry(shape, ui, x, y, w, h);
    cJSON_AddStringToObject(shape, "id", id);
    cJSON_AddStringToObject(shape, "type", kind);
    cJSON_AddStringToObject(shape, "color", color);
    cJSON_AddItemToArray(ui->nodes, shape);
    return shape;
}

static void label(EditorScene *ui, const char *id, const char *text, const char *color, int size,
                  int centered, double x, double y, double w, double h) {
    cJSON *shape = node(ui, id, "text", color, x, y, w, h);
    cJSON_AddStringToObject(shape, "text", text);
    cJSON_AddStringToObject(shape, "align", centered ? "center" : "left");
    cJSON_AddNumberToObject(shape, "fontSize", size * ui->scale);
}

static void target(EditorScene *ui, const char *id, const char *title,
                   double x, double y, double w, double h) {
    cJSON *action = cJSON_CreateObject();
    geometry(action, ui, x, y, w, h);
    cJSON_AddStringToObject(action, "id", id);
    cJSON_AddStringToObject(action, "label", title);
    cJSON_AddItemToArray(ui->actions, action);
}

static void button(EditorScene *ui, const char *id, const char *title, int emphasis,
                   double x, double y, double w, double h) {
    char text_id[72];
    const char *fill = emphasis == 2 ? ui->primary : emphasis ? ui->focus : ui->surface;
    cJSON *shape = node(ui, id, "rect", fill, x, y, w, h);
    cJSON_AddNumberToObject(shape, "radius", 9 * ui->scale);
    snprintf(text_id, sizeof(text_id), "%s-label", id);
    label(ui, text_id, title, emphasis == 2 ? ui->on_primary : ui->text, 21, 1,
          x + 5, y + (h - 29) / 2, w - 10, 29);
    target(ui, id, title, x, y, w, h);
}

/* Display only a short tail of long fields, and no characters of a secret. */
static const char *display_value(PrinterEditor *editor, int field, size_t limit, char *mask) {
    size_t capacity;
    const char *value = field_value(editor, field, &capacity);
    size_t length = strlen(value);
    if (field == SECRET) {
        if (!length) return editor->has_secret ? "已保存" : "";
        if (length > 32) length = 32;
        memset(mask, '*', length);
        mask[length] = 0;
        return mask;
    }
    if (length <= limit) return value;
    const char *tail = value + length - limit;
    while ((*tail & 0xc0) == 0x80) tail++;
    return tail;
}

static void form(EditorScene *ui, PrinterEditor *editor) {
    for (int i = 0; i < 3; i++) {
        char id[12];
        snprintf(id, sizeof(id), "kind-%d", i);
        button(ui, id, kind_labels[i], i == editor->kind, 72 + 298 * i, 140, 284, 54);
    }
    int y = 224;
    for (int i = 0; i < FIELD_COUNT; i++) {
        if (i == SERIAL && editor->kind != 0) continue;
        char id[12], value_id[16], mask[33];
        snprintf(id, sizeof(id), "field-%d", i);
        snprintf(value_id, sizeof(value_id), "%s-value", id);
        const char *title = field_title(editor, i);
        const char *value = display_value(editor, i, 48, mask);
        cJSON_AddNumberToObject(node(ui, id, "rect", ui->surface, 72, y, 880, 58),
                                "radius", 8 * ui->scale);
        char title_id[18];
        snprintf(title_id, sizeof(title_id), "%s-title", id);
        label(ui, title_id, title, ui->text, 20, 0, 92, y + 16, 190, 28);
        label(ui, value_id, *value ? value : i == NAME || (i == SECRET && editor->kind == 1)
              ? "可选" : "输入", *value ? ui->text : ui->muted, 20, 0, 305, y + 16, 600, 28);
        target(ui, id, title, 72, y, 880, 58);
        y += 70;
    }
    button(ui, "control", editor->allow_control ? "打印机控制  开" : "打印机控制  关",
           editor->allow_control, 72, 536, 204, 50);
    button(ui, "connect", *editor->id ? "保存" : "连接", 2, 742, 640, 210, 58);
}

static void keyboard(EditorScene *ui, PrinterEditor *editor) {
    char mask[33];
    const char *title = field_title(editor, editor->field);
    const char *value = display_value(editor, editor->field, 52, mask);
    label(ui, "entry-title", title, ui->muted, 20, 0, 72, 154, 880, 32);
    cJSON_AddNumberToObject(node(ui, "entry", "rect", ui->surface, 72, 198, 880, 72),
                            "radius", 10 * ui->scale);
    label(ui, "entry-value", *value ? value : "输入", *value ? ui->text : ui->muted, 30,
          0, 94, 218, 832, 40);
    /* Address entry gives octets, ports and path separators wide keys.
     * Access codes and serials are alphanumeric, so keep the number row. */
    static const char *const address[] = {"123.","456:","789/","-0_@"};
    int numeric=editor->keyboard==NUMERIC, symbols=editor->keyboard==SYMBOLS;
    int upper=editor->keyboard==UPPER;
    for (int row=0;row<4;row++) {
        const char *keys=numeric?address[row]:desk_key_row(row,upper,symbols);
        int pitch=numeric?162:88, x=desk_key_left(pitch,(int)strlen(keys));
        for(int i=0;keys[i];i++){
            char id[8],caption[]={keys[i],0};
            snprintf(id,sizeof id,"key-%02x",(unsigned char)keys[i]);
            button(ui,id,caption,0,x+i*pitch+4,295+row*78,pitch-8,69);
        }
    }
    button(ui,"letters",numeric?"ABC":upper?"小写":"大写",upper,72,622,132,68);
    button(ui,"symbols",symbols?(editor->field==ADDRESS?"123":"ABC"):"#+=",symbols,214,622,114,68);
    if(editor->field==ADDRESS)button(ui,"address-pad","IP 地址",numeric,338,622,266,68);
    else button(ui,"space","空格",0,338,622,266,68);
    button(ui,"erase","退格",0,614,622,142,68);
    button(ui,editor->quick?"connect":"done",editor->quick?"连接":"完成",2,766,622,186,68);
}

#include "printer_cloud_editor.inc"

cJSON *desk_printer_editor_scene(Desk *d) {
    PrinterEditor *editor = d->printer_editor;
    int light = !strcmp(dj_str(d->settings, "theme", "dark"), "light");
    EditorScene ui = {
        .nodes = cJSON_CreateArray(), .actions = cJSON_CreateArray(),
        .sx = d->width / 1024., .sy = d->height / 768.,
        .background = light ? "#F3F3F4" : "#18181B",
        .panel = light ? "#fafafa" : "#202023",
        .surface = light ? "#eeeeef" : "#2b2b2e",
        .focus = light ? "#d4d4d6" : "#4b4b50",
        .text = light ? "#202023" : "#f2f2f3",
        .muted = light ? "#626267" : "#b5b5ba",
        .primary = light ? "#27272b" : "#e7e7e9",
        .on_primary = light ? "#fafafa" : "#1c1c1f"
    };
    ui.scale = fmin(ui.sx, ui.sy);
    cJSON *scene = cJSON_CreateObject();
    cJSON_AddNumberToObject(scene, "width", d->width);
    cJSON_AddNumberToObject(scene, "height", d->height);
    cJSON_AddStringToObject(scene, "background", ui.background);
    cJSON_AddItemToObject(scene, "nodes", ui.nodes);
    cJSON_AddItemToObject(scene, "actions", ui.actions);
    cJSON_AddNumberToObject(node(&ui, "printer-connection-panel", "rect", ui.panel, 42, 76, 940, 656),
                            "radius", 18 * ui.scale);
    cJSON_AddNumberToObject(node(&ui, "back-fill", "rect", light ? "#E8E8EB" : "#141416", 20, 14, 92, 40),
                            "radius", 11 * ui.scale);
    label(&ui, "back-label", "‹ 返回", light ? "#56585F" : "#ADADB5", 16, 1, 20, 22.5, 92, 25);
    target(&ui, "back", "返回", 18, 12, 96, 44);
    label(&ui, "editor-title", editor->cloud?"拓竹云":*editor->id ? "连接设置" : "连接打印机",
          ui.text, 27, 0, 133, 15, 700, 40);
    if (editor->cloud) cloud_editor_draw(d,&ui,editor,light);
    else if (editor->field == FORM) form(&ui, editor);
    else keyboard(&ui, editor);
    if(!editor->cloud&&editor->cloud_available&&editor->kind==0&&
       (editor->field==FORM||editor->quick))
        button(&ui,"cloud-open","拓竹云",0,editor->field==FORM?72:766,editor->field==FORM?640:87,186,58);
    if (!editor->cloud && *editor->notice)
        label(&ui, "editor-notice", editor->notice, light ? "#9c372c" : "#f0a496",
              19, 0, 72, editor->field==FORM?610:103, editor->field==FORM?880:668, 30);
    const cJSON *focused = cJSON_GetArrayItem(ui.actions, d->home.option);
    if (focused) {
        double inset = 3 * ui.scale;
        cJSON *marker = node(&ui, "editor-focus", "rect", light ? "#25252A" : "#E4E4E8", 0, 0, 1, 1);
        dj_set(marker, "x", cJSON_CreateNumber(dj_num(focused, "x", 0) + inset));
        dj_set(marker, "y", cJSON_CreateNumber(dj_num(focused, "y", 0) + inset));
        dj_set(marker, "width", cJSON_CreateNumber(dj_num(focused, "width", 0) - 2 * inset));
        dj_set(marker, "height", cJSON_CreateNumber(dj_num(focused, "height", 0) - 2 * inset));
        cJSON_AddStringToObject(marker, "motion", "action-focus");
        cJSON_AddNumberToObject(marker, "focusInset", inset);
        cJSON_AddNumberToObject(marker, "opacity", 0.13);
        cJSON_AddNumberToObject(marker, "radius", 11 * ui.scale);
    }
    return scene;
}
