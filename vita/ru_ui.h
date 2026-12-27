/* The port overlay has its own 5x7 bitmap font, separate from the guest UI. */
#ifndef VITA_RU_UI_H
#define VITA_RU_UI_H
static const uint8_t *ru_next_glyph(const char **input) {
    const unsigned char *p=(const unsigned char *)*input;
    unsigned ch=*p++;
    if ((ch==0xd0 || ch==0xd1) && (*p&0xc0)==0x80)
        ch=((ch&31)<<6) | (*p++ & 63);
    *input=(const char *)p;
    if (ch<128) return nga_glyph_5x7((char)ch);
    if (ch>=0x430 && ch<=0x44f) ch-=32;
    static const uint8_t yo[7]={10,0,31,16,30,16,31};
    static const uint8_t alphabet[32][7]={
        {14,17,17,31,17,17,17}, {31,16,16,30,17,17,30}, /* А Б */
        {30,17,17,30,17,17,30}, {31,16,16,16,16,16,16}, /* В Г */
        { 6,10,10,10,10,31,17}, {31,16,16,30,16,16,31}, /* Д Е */
        {21,21,21,14,21,21,21}, {14,17, 1, 6, 1,17,14}, /* Ж З */
        {17,17,19,21,25,17,17}, {10, 4,17,19,21,25,17}, /* И Й */
        {17,18,20,24,20,18,17}, { 7, 9, 9, 9, 9, 9,17}, /* К Л */
        {17,27,21,21,17,17,17}, {17,17,17,31,17,17,17}, /* М Н */
        {14,17,17,17,17,17,14}, {31,17,17,17,17,17,17}, /* О П */
        {30,17,17,30,16,16,16}, {14,17,16,16,16,17,14}, /* Р С */
        {31, 4, 4, 4, 4, 4, 4}, {17,17,17,15, 1,17,14}, /* Т У */
        { 4,14,21,21,21,14, 4}, {17,17,10, 4,10,17,17}, /* Ф Х */
        {18,18,18,18,18,31, 1}, {17,17,17,15, 1, 1, 1}, /* Ц Ч */
        {21,21,21,21,21,21,31}, {21,21,21,21,21,31, 1}, /* Ш Щ */
        {24, 8, 8,14, 9, 9,14}, {17,17,17,29,21,21,29}, /* Ъ Ы */
        {16,16,16,30,17,17,30}, {14,17, 1, 7, 1,17,14}, /* Ь Э */
        {18,21,21,29,21,21,18}, {15,17,17,15, 5, 9,17}  /* Ю Я */
    };
    if (ch==0x401 || ch==0x451) return yo;
    return ch>=0x410 && ch<=0x42f ? alphabet[ch-0x410] : nga_glyph_5x7(' ');
}
static size_t ru_width(const char *text) {
    size_t length=0;
    while (*text) { ru_next_glyph(&text); ++length; }
    return length;
}
static const char *ru_switch(int on) { return on ? "ВКЛ" : "ВЫКЛ"; }
static int ru_menu_rows(char lines[10][96], int locked[10]) {
    if (nga_menu_tab==0) {
        static const char *modes[]={"СОВРЕМЕННЫЙ","ОРИГИНАЛ","СВОЙ"};
        static const char *res[]={"424X240","480X272","720X408","960X544"};
        static const char *fps[]={"30 КАДРОВ/С","60 КАДРОВ/С","120 КАДРОВ/С","СИНХРОНИЗАЦИЯ","БЕЗ ЛИМИТА"};
        snprintf(lines[0],96,"РЕЖИМ: %s",modes[nga_gfx_mode]);
        snprintf(lines[1],96,"РЕНДЕР: %s",gles_enabled ? "FLUXGL" : "ПРОГРАММНЫЙ");
        snprintf(lines[2],96,"РАЗРЕШЕНИЕ 3D: %s",res[gles_res_preset>=0 && gles_res_preset<=3 ? gles_res_preset : 3]);
        snprintf(lines[3],96,"ПЛАВНОСТЬ 3D: %s",ru_switch(gles_persp_fix));
        snprintf(lines[4],96,"ФИЛЬТР: %s",gles_tex_linear ? "ЛИНЕЙНЫЙ" : "БЛИЖАЙШИЙ ПИКСЕЛЬ");
        snprintf(lines[5],96,"ЭКРАН: 960X544");
        snprintf(lines[6],96,"ФИКС. ДИСТАНЦИЯ КАМЕРЫ: %s",ru_switch(nga_keep_cam_dist));
        snprintf(lines[7],96,"ЧАСТОТА: %s",fps[nga_fps_mode]);
        snprintf(lines[8],96,"ЗВУК: %s",ru_switch(!nga_audio_muted));
        snprintf(lines[9],96,"ВЕРНУТЬСЯ В ИГРУ");
        for (int i=1;i<=7;++i) locked[i]=(i==5 || nga_gfx_mode!=2);
        return 10;
    }
    if (nga_menu_tab==1) {
        snprintf(lines[0],96,"ВСЕ УРОВНИ И ФОРМЫ: %s",ru_switch(nga_cheat_all_levels));
        snprintf(lines[1],96,"БЕССМЕРТИЕ: %s",ru_switch(nga_cheat_inf_health));
        snprintf(lines[2],96,"СКОРОСТЬ: %d.%dX",nga_cheat_speed_mult/10,nga_cheat_speed_mult%10);
        snprintf(lines[3],96,"СИЛА ПРЫЖКА: %d.%dX",nga_cheat_jump_mult/10,nga_cheat_jump_mult%10);
        snprintf(lines[4],96,"ВЕРНУТЬСЯ В ИГРУ");
        return 5;
    }
    static const char *actions[]={"ВПЕРЁД","НАЗАД","ВЛЕВО","ВПРАВО","ПРЫЖОК","СМЕНА ФОРМЫ"};
    for (int i=0;i<6;++i)
        snprintf(lines[i],96,"%s: %s",actions[i],nga_menu_rebind_idx==i ?
                 "НАЖМИТЕ КНОПКУ..." : nga_gp_btn_name(nga_gp_bind[i]));
    snprintf(lines[6],96,"СБРОСИТЬ УПРАВЛЕНИЕ");
    snprintf(lines[7],96,"ВЕРНУТЬСЯ В ИГРУ");
    return 8;
}
#endif
