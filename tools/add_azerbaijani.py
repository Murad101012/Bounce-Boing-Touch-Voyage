#!/usr/bin/env python3
"""
Add Azerbaijani (Azərbaycanca) language support to Bounce Boing Voyage:
  1. Adds the 10 missing Azerbaijani glyphs (Ç, Ə, ə, Ğ, ğ, ı, İ, Ö, Ş, ş)
     to both FONT_MENU_MEDIUM.{ntx,bin} and FONT_MENU_SMALL.{ntx,bin} by
     compositing directly from existing glyphs in each font's own ARGB4444
     palette so style, outline, and anti-aliasing match natively.
  2. Appends Azərbaycanca (lang_id=100, code="az", 143 strings) to
     localization.bin (idempotent; keeps clean backups in .orig_lang/).
"""
import os
import shutil
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GAME_DIR = os.path.join(ROOT, "build", "sis-game")
ORIG_DIR = os.path.join(GAME_DIR, ".orig_lang")

AZ_LANG_ID = 100

AZ_STRINGS = [
    "Azərbaycanca",                                                     # 0 LANGUAGE_NAME
    "az",                                                               # 1 LANGUAGE_CODE
    "Seç",                                                              # 2 LANGUAGE_SELECT
    "Dil seçin",                                                        # 3 LANGUAGE_CHOOSE
    "Seç",                                                              # 4 SK_SELECT
    "Çıxış",                                                            # 5 SK_EXIT
    "Geri",                                                             # 6 SK_BACK
    "Tamam",                                                            # 7 SK_OK
    "Bəli",                                                             # 8 SK_YES
    "Xeyr",                                                             # 9 SK_NO
    "Davam et",                                                         # 10 SK_RESUME
    "Davam et",                                                         # 11 SK_CONTINUE
    "Ləğv et",                                                          # 12 SK_CANCEL
    "Bounce",                                                           # 13 MI_TITLE
    "Oyna",                                                             # 14 MI_MAIN_PLAY
    "Reytinqlər",                                                       # 15 MI_MAIN_HIGHSCORES
    "Seçimlər",                                                         # 16 MI_MAIN_OPTIONS
    "Port seçimləri",                                                   # 17 MI_MAIN_NGAGE (repurposed for Port Settings)
    "Çıxış",                                                            # 18 MI_MAIN_EXIT
    "Seçimlər",                                                         # 19 MT_OPTIONS
    "Oyun məlumatı",                                                    # 20 MI_OPTIONS_GAMEDATA
    "Səs",                                                              # 21 MI_OPTIONS_AUDIO
    "Dil",                                                              # 22 MI_OPTIONS_LANGUAGE
    "Düymələr",                                                         # 23 MI_OPTIONS_KEYS
    "Ekran",                                                            # 24 MI_OPTIONS_DISPLAY
    "Haqqında",                                                         # 25 MI_OPTIONS_ABOUT
    "Haqqında",                                                         # 26 MT_OPTIONS_ABOUT
    "© 2008 Nokia.",                                                    # 27 MI_OPTIONS_COPYRIGHT
    "Nokia, N\xadGage, N\xadGage\xa0Arena loqosu və Bounce Nokia Corporation şirkətinin ticarət nişanları və ya qeydiyyatlı ticarət nişanlarıdır.", # 28
    "Nokia, Nokia Corporation şirkətinin qeydiyyatlı ticarət nişanıdır.", # 29
    "Bütün hüquqlar qorunur.",                                          # 30 MI_OPTIONS_RIGHTS
    "Nokia tərəfindən nəşr edilib",                                     # 31 MI_OPTIONS_PUBLISHER
    "-Prodüser-\nSami Nurmio\n\n-Brend və Marketinq Meneceri-\nAri Tulla\n\n-QA Meneceri-\nDean Bent\n\n-Biznesin İnkişafı Meneceri-\nJouni Hytönen\n\n-Təchizat Meneceri-\nOuti Wuorenheimo\n\n-İnkişaf Dəstəyi-\nJan Bonnevier\nJesus Ruiz\nIgor Selivanov\n\n-Xüsusi təşəkkür-\nMr. Sherwin Pao\nNinja", # 32
    "-Oyun Prodüseri-\nNiklas Hed\n\n-Baş Dizayner-\nLauri Konttori\n\n-Texniki Direktor-\nJani Kajala\n\n-Baş Proqramçılar-\nTuomo Lehtinen\nMiika Virtanen\n\n-Platforma Proqramçıları-\nMiika Virtanen\nTuomo Lehtinen\nPetri Ketonen\n\n-Bədii Direktor-\nIlmari Hakkola\n\n-Qrafik Dizaynerlər-\nTuomas Erikoinen\nTero Koivu\nJoonas Mäkilä\n\n-Əl Rəsmləri-\nLauri Konttori\nTuomas Erikoinen\nJukka Rajaniemi\n\n-Piksel Qrafika-\nTuomas Erikoinen\nJuha Impivaara\n\n-Xüsusi təşəkkür-\nJoonas Palmgren\nKim Dikert\nKimmo Karlsson", # 33
    "-Səs və Musiqi Dizaynı-\nStakula\n\n-Səsləndirmə-\nLauri Konttori", # 34
    "-QA Meneceri-\nRaine Mäki\n\n-QA Komandası-\nAleksei Semenov\nEvans Mbugua\nJussi Rossi\nKiarii Ngua\nOlli Pelkonen\nStefano Petricci\n\n", # 35
    "-Xarici QA-\nBabel Media",                                         # 36
    "Oyun məlumatı",                                                    # 37 MT_GAMEDATA
    "Oyun irəliləyişini sil",                                           # 38 MI_GAMEDATA_ERASEGAME
    "Rekordlarımı sil",                                                 # 39 MI_GAMEDATA_ERASEHIGHSCORES
    "Oyun irəliləyişini silmək istədiyinizə əminsiniz?",                # 40 TEXT_GAMEDATA_ERASEPROMPT
    "Səs",                                                              # 41 MT_AUDIO
    "Ümumi",                                                            # 42 MI_AUDIO_MASTERVOLUME
    "Musiqi",                                                           # 43 MI_AUDIO_MUSICVOLUME
    "Effektlər",                                                        # 44 MI_AUDIO_SOUNDVOLUME
    "Dil",                                                              # 45 MT_OPTIONS_LANGUAGE
    "Düymələr",                                                         # 46 MT_KEYS
    "düymə",                                                            # 47 MI_KEYS_KEY
    "Tullan",                                                           # 48 MI_KEYS_JUMP
    "İrəli",                                                            # 49 MI_KEYS_FORWARD
    "Geri",                                                             # 50 MI_KEYS_BACKWARDS
    "Sol",                                                              # 51 MI_KEYS_LEFT
    "Sağ",                                                              # 52 MI_KEYS_RIGHT
    "Formanı dəyiş",                                                    # 53 MI_KEYS_CHANGEFORM
    "Standart düymələr",                                                # 54 MI_KEYS_DEFAULTKEYS
    "Yadda saxla və çıx",                                               # 55 MI_KEYS_SAVEANDEXIT
    "Yadda saxlamaq istədiyinizə əminsiniz?",                           # 56 TEXT_KEY_OPTIONS_SAVE_CONFIRMATION
    "Ekran",                                                            # 57 MT_DISPLAY
    "Standarta qaytar",                                                 # 58 MI_DISPLAY_ORIENTATION_DEFAULT
    "Sola çevir",                                                       # 59 MI_DISPLAY_ORIENTATION_LEFT
    "Sağa çevir",                                                       # 60 MI_DISPLAY_ORIENTATION_RIGHT
    "Tərsinə çevir",                                                    # 61 MI_DISPLAY_ORIENTATION_FLIP
    "İdarəetmə düyməsi",                                                # 62 MI_KEYS_CONTROLLER_KEY
    "▲",                                                                # 63
    "▼",                                                                # 64
    "◄",                                                                # 65
    "►",                                                                # 66
    "●",                                                                # 67
    "0",                                                                # 68
    "1",                                                                # 69
    "2",                                                                # 70
    "3",                                                                # 71
    "4",                                                                # 72
    "5",                                                                # 73
    "6",                                                                # 74
    "7",                                                                # 75
    "8",                                                                # 76
    "9",                                                                # 77
    "*",                                                                # 78
    "#",                                                                # 79
    "↕",                                                                # 80
    "‼",                                                                # 81
    "Düymələr dəyişdirildi. Yadda saxlamaq istədiyinizə əminsiniz?",    # 82 TEXT_KEYS_SAVE_PROMPT
    "Standart düymələri bərpa etmək istədiyinizə əminsiniz?",           # 83 TEXT_KEYS_RESET_PROMPT
    "Qoşulur. Zəhmət olmasa gözləyin...",                               # 84 TEXT_ONLINE_WAIT
    "Uğursuz oldu",                                                     # 85 TEXT_ONLINE_FAILED
    "Yenidən cəhd edilsin?",                                            # 86 TEXT_ONLINE_TRYAGAINPROMPT
    "Bağlantı kəsildi",                                                 # 87 TEXT_ONLINE_ERROR_CONNECTIONLOST
    "Fasilə",                                                           # 88 MT_PAUSE_TITLE
    "Davam et",                                                         # 89 MI_PAUSE_RESUME
    "Yenidən başla",                                                    # 90 MI_PAUSE_RESTART
    "Dünya xəritəsi",                                                   # 91 MI_PAUSE_WORLDMAP
    "Oyunu bitir",                                                      # 92 MI_PAUSE_ENDGAME
    "Whoomy Zoomy",                                                     # 93 TEXT_HIGHSCORES_SCORELEVELNAME_1
    "Boing Bowley",                                                     # 94 TEXT_HIGHSCORES_SCORELEVELNAME_2
    "Boom Bangy",                                                       # 95 TEXT_HIGHSCORES_SCORELEVELNAME_3
    "Ümumi xal",                                                        # 96 TEXT_HIGHSCORES_TOTALSCORE
    "Rekordlar",                                                        # 97 MT_HIGHSCORES_LOCALHIGHSCORES
    "Onlayn reytinqlər",                                                # 98 MT_HIGHSCORES_GLOBALHIGHSCORES
    "Mərhələ seçin",                                                    # 99 MT_HIGHSCORES_SELECT_LEVEL
    "Xal",                                                              # 100 TEXT_INGAME_TOTALPOINTS
    "x",                                                                # 101 TEXT_HIGHSCORES_UNITPOINTS
    "Can",                                                              # 102 TEXT_INGAME_LIVES
    "Yeni rekord",                                                      # 103 TEXT_INGAME_NEWHIGHSCORE
    "Mərhələ tamamlandı!",                                              # 104 TEXT_INGAME_LEVELCOMPLETE
    "Oyun bitdi!",                                                      # 105 TEXT_INGAME_GAMEOVER
    "Şəxsi rekord",                                                     # 106 TEXT_INGAME_OWNHIGHSCORE
    "Mükəmməl",                                                         # 107 TEXT_INGAME_PERFECT
    "Xalı N\xadGage\xa0Arena-ya göndər?",                               # 108 TEXT_INGAME_SUBMITHIGHSCORE
    "N\xadGage\xa0Arena-ya daxil olun?",                                # 109 TEXT_ARENA_LOGIN
    "N\xadGage\xa0Arena-dan çıxın?",                                    # 110 TEXT_ARENA_LOGOUT
    "Uğurla göndərildi",                                                # 111 TEXT_ARENA_SEND_SUCCESS
    "Göndərmək alınmadı. Yenidən cəhd edilsin?",                        # 112 TEXT_ARENA_ERROR_SENDFAILED
    "Zəhmət olmasa gözləyin. Xal göndərilir.",                          # 113 TEXT_LOADING_SENDING
    "Zəhmət olmasa gözləyin. Xallar yüklənir.",                         # 114 TEXT_LOADING_RECEIVING
    "Onlayn reytinqləri görmək üçün N\xadGage\xa0Arena-ya qoşulmalısınız.", # 115
    "Onlayn reytinq göndərmək üçün N\xadGage\xa0Arena-ya qoşulmalısınız.",  # 116
    "Hərəkət etmək üçün ${KEYS_MOVE} istifadə edin.",                   # 117 TEXT_TUTORIAL_MOVE_CONTROLS
    "Tullanmaq üçün ${KEY_JUMP} istifadə edin.",                        # 118 TEXT_TUTORIAL_JUMP_CONTROLS
    "Formanı dəyişmək üçün ${KEY_FORMCHANGE} istifadə edin.",           # 119 TEXT_TUTORIAL_FORM
    "Topu nişan almaq üçün ${KEYS_CANNON} istifadə edin. Tullanma düyməsi ilə atəş açın.", # 120
    "Təbriklər! İlk bonusu toplayaraq N\xadGage xal mükafatı açdınız. Mükafatlara N\xadGage tətbiqində baxa bilərsiniz.", # 121
    "Yeni bonus mərhələsi açdınız. Orada oynayın və xallarınızı paylaşın.", # 122
    "Dünya xəritəsində gəzmək üçün ${KEYS_WORLDMAP} istifadə edin.",    # 123 TEXT_TUTORIAL_WORLDMAP_CONTROLS
    "Yüklənir...",                                                      # 124 TEXT_LOADING_LOADING
    "Sınaq versiyası bitdi. Daha çox məzmun üçün tam versiyanı alın.",  # 125
    "Təbriklər! Pis Hipnotoid məğlub edildi və Pongpingy dünyası yenidən təhlükəsizdir.", # 126 TEXT_END
    "www.bouncegame.com/award",                                         # 127
    "www.bouncegame.com",                                               # 128
    " ",                                                                # 129
    "/",                                                                # 130
    "Sınaq",                                                            # 131 TEXT_TRIAL
    "Oyunun yaddaşı doldu!\n\nDigər proqramları bağlayıb yaddaş boşaldın və oyunu yenidən başladın.", # 132
    "Məlumat zədələnib. Silinsin?",                                     # 133 TEXT_ERROR_DATACORRUPTED
    "Cihazın yaddaşı doludur - məlumat yadda saxlanılmadı.",            # 134 TEXT_ERROR_OUTOFSAVESPACE
    "Yadda saxlayarkən məlumat zədələndi. Yenidən yadda saxlanılır…",   # 135
    "Yükləmə uğursuz oldu. Oyunu yenidən başladın və təkrar cəhd edin.", # 136
    "Çıxmaq istədiyinizə əminsiniz?",                                   # 137 TEXT_EXIT_CONFIRMATION
    "Saxlanılmış məlumat zədələnib. Standart seçimlər bərpa edildi.",   # 138
    "Bu düymə kombinasiyasına ${KEYS_INVALID} icazə verilmir.",         # 139
    "Hamısını yaşamaq üçün tam versiyanı alın! ",                       # 140
    "fərqli top formaları!",                                            # 141
    "qeyri-adi dünyalar!",                                              # 142
]
assert len(AZ_STRINGS) == 143

UZ_LANG_ID = 101

UZ_STRINGS = [
    "O'zbekcha",                                                        # 0 LANGUAGE_NAME
    "uz",                                                               # 1 LANGUAGE_CODE
    "Tanlash",                                                          # 2 LANGUAGE_SELECT
    "Tilni tanlang",                                                    # 3 LANGUAGE_CHOOSE
    "Tanlash",                                                          # 4 SK_SELECT
    "Chiqish",                                                          # 5 SK_EXIT
    "Orqaga",                                                           # 6 SK_BACK
    "OK",                                                               # 7 SK_OK
    "Ha",                                                               # 8 SK_YES
    "Yo'q",                                                             # 9 SK_NO
    "Davom etish",                                                      # 10 SK_RESUME
    "Davom etish",                                                      # 11 SK_CONTINUE
    "Bekor qilish",                                                     # 12 SK_CANCEL
    "Bounce",                                                           # 13 MI_TITLE
    "O'ynash",                                                          # 14 MI_MAIN_PLAY
    "Rekordlar",                                                        # 15 MI_MAIN_HIGHSCORES
    "Sozlamalar",                                                       # 16 MI_MAIN_OPTIONS
    "Port sozlamalari",                                                 # 17 MI_MAIN_NGAGE (repurposed for Port Settings)
    "Chiqish",                                                          # 18 MI_MAIN_EXIT
    "Sozlamalar",                                                       # 19 MT_OPTIONS
    "O'yin ma'lumotlari",                                               # 20 MI_OPTIONS_GAMEDATA
    "Ovoz",                                                             # 21 MI_OPTIONS_AUDIO
    "Til",                                                              # 22 MI_OPTIONS_LANGUAGE
    "Tugmalar",                                                         # 23 MI_OPTIONS_KEYS
    "Ekran",                                                            # 24 MI_OPTIONS_DISPLAY
    "O'yin haqida",                                                     # 25 MI_OPTIONS_ABOUT
    "O'yin haqida",                                                     # 26 MT_OPTIONS_ABOUT
    "© 2008 Nokia.",                                                    # 27 MI_OPTIONS_COPYRIGHT
    "Nokia, N\xadGage, N\xadGage\xa0Arena logotipi va Bounce Nokia Corporation kompaniyasining savdo belgilari yoki ro'yxatdan o'tgan savdo belgilaridir.", # 28
    "Nokia - Nokia Corporation kompaniyasining ro'yxatdan o'tgan savdo belgisidir.", # 29
    "Barcha huquqlar himoyalangan.",                                    # 30 MI_OPTIONS_RIGHTS
    "Nokia tomonidan nashr etilgan",                                    # 31 MI_OPTIONS_PUBLISHER
    "-Prodyuser-\nSami Nurmio\n\n-Brend va Marketing Menejeri-\nAri Tulla\n\n-QA Menejeri-\nDean Bent\n\n-Biznesni Rivojlantirish Menejeri-\nJouni Hytönen\n\n-Ta'minot Menejeri-\nOuti Wuorenheimo\n\n-Ishlab Chiqish Yordami-\nJan Bonnevier\nJesus Ruiz\nIgor Selivanov\n\n-Alohida minnatdorchilik-\nMr. Sherwin Pao\nNinja", # 32
    "-O'yin Prodyuseri-\nNiklas Hed\n\n-Bosh Dizayner-\nLauri Konttori\n\n-Texnik Direktor-\nJani Kajala\n\n-Bosh Dasturchilar-\nTuomo Lehtinen\nMiika Virtanen\n\n-Platforma Dasturchilari-\nMiika Virtanen\nTuomo Lehtinen\nPetri Ketonen\n\n-Badiiy Direktor-\nIlmari Hakkola\n\n-Grafik Dizaynerlar-\nTuomas Erikoinen\nTero Koivu\nJoonas Mäkilä\n\n-Qo'l Rasmlari-\nLauri Konttori\nTuomas Erikoinen\nJukka Rajaniemi\n\n-Piksel Grafika-\nTuomas Erikoinen\nJuha Impivaara\n\n-Alohida minnatdorchilik-\nJoonas Palmgren\nKim Dikert\nKimmo Karlsson", # 33
    "-Ovoz va Musiqa Dizayni-\nStakula\n\n-Ovozlashtirish-\nLauri Konttori", # 34
    "-QA Menejeri-\nRaine Mäki\n\n-QA Jamoasi-\nAleksei Semenov\nEvans Mbugua\nJussi Rossi\nKiarii Ngua\nOlli Pelkonen\nStefano Petricci\n\n", # 35
    "-Tashqi QA-\nBabel Media",                                         # 36
    "O'yin ma'lumotlari",                                               # 37 MT_GAMEDATA
    "O'yin jarayonini o'chirish",                                       # 38 MI_GAMEDATA_ERASEGAME
    "Rekordlarni o'chirish",                                            # 39 MI_GAMEDATA_ERASEHIGHSCORES
    "O'yin jarayonini o'chirishga ishonchingiz komilmi?",               # 40 TEXT_GAMEDATA_ERASEPROMPT
    "Ovoz",                                                             # 41 MT_AUDIO
    "Umumiy",                                                           # 42 MI_AUDIO_MASTERVOLUME
    "Musiqa",                                                           # 43 MI_AUDIO_MUSICVOLUME
    "Effektlar",                                                        # 44 MI_AUDIO_SOUNDVOLUME
    "Til",                                                              # 45 MT_OPTIONS_LANGUAGE
    "Tugmalar",                                                         # 46 MT_KEYS
    "tugma",                                                            # 47 MI_KEYS_KEY
    "Sakrash",                                                          # 48 MI_KEYS_JUMP
    "Oldinga",                                                          # 49 MI_KEYS_FORWARD
    "Orqaga",                                                           # 50 MI_KEYS_BACKWARDS
    "Chapga",                                                           # 51 MI_KEYS_LEFT
    "O'ngga",                                                           # 52 MI_KEYS_RIGHT
    "Shaklni o'zgartirish",                                             # 53 MI_KEYS_CHANGEFORM
    "Standart tugmalar",                                                # 54 MI_KEYS_DEFAULTKEYS
    "Saqlash va chiqish",                                               # 55 MI_KEYS_SAVEANDEXIT
    "Saqlashga ishonchingiz komilmi?",                                  # 56 TEXT_KEY_OPTIONS_SAVE_CONFIRMATION
    "Ekran",                                                            # 57 MT_DISPLAY
    "Standart holat",                                                   # 58 MI_DISPLAY_ORIENTATION_DEFAULT
    "Chapga burish",                                                    # 59 MI_DISPLAY_ORIENTATION_LEFT
    "O'ngga burish",                                                    # 60 MI_DISPLAY_ORIENTATION_RIGHT
    "Teskari burish",                                                   # 61 MI_DISPLAY_ORIENTATION_FLIP
    "Boshqaruv tugmasi",                                                # 62 MI_KEYS_CONTROLLER_KEY
    "▲",                                                                # 63
    "▼",                                                                # 64
    "◄",                                                                # 65
    "►",                                                                # 66
    "●",                                                                # 67
    "0",                                                                # 68
    "1",                                                                # 69
    "2",                                                                # 70
    "3",                                                                # 71
    "4",                                                                # 72
    "5",                                                                # 73
    "6",                                                                # 74
    "7",                                                                # 75
    "8",                                                                # 76
    "9",                                                                # 77
    "*",                                                                # 78
    "#",                                                                # 79
    "↕",                                                                # 80
    "‼",                                                                # 81
    "Tugmalar o'zgartirildi. Saqlashga ishonchingiz komilmi?",          # 82 TEXT_KEYS_SAVE_PROMPT
    "Standart tugmalarni tiklashga ishonchingiz komilmi?",              # 83 TEXT_KEYS_RESET_PROMPT
    "Ulanmoqda. Iltimos, kuting...",                                    # 84 TEXT_ONLINE_WAIT
    "Muvaffaqiyatsiz",                                                  # 85 TEXT_ONLINE_FAILED
    "Qayta urinib ko'rasizmi?",                                         # 86 TEXT_ONLINE_TRYAGAINPROMPT
    "Aloqa uzildi",                                                     # 87 TEXT_ONLINE_ERROR_CONNECTIONLOST
    "Pauza",                                                            # 88 MT_PAUSE_TITLE
    "Davom etish",                                                      # 89 MI_PAUSE_RESUME
    "Qayta boshlash",                                                   # 90 MI_PAUSE_RESTART
    "Dunyo xaritasi",                                                   # 91 MI_PAUSE_WORLDMAP
    "O'yinni tugatish",                                                 # 92 MI_PAUSE_ENDGAME
    "Whoomy Zoomy",                                                     # 93 TEXT_HIGHSCORES_SCORELEVELNAME_1
    "Boing Bowley",                                                     # 94 TEXT_HIGHSCORES_SCORELEVELNAME_2
    "Boom Bangy",                                                       # 95 TEXT_HIGHSCORES_SCORELEVELNAME_3
    "Umumiy ball",                                                      # 96 TEXT_HIGHSCORES_TOTALSCORE
    "Rekordlar",                                                        # 97 MT_HIGHSCORES_LOCALHIGHSCORES
    "Onlayn rekordlar",                                                 # 98 MT_HIGHSCORES_GLOBALHIGHSCORES
    "Bosqichni tanlang",                                                # 99 MT_HIGHSCORES_SELECT_LEVEL
    "Ball",                                                             # 100 TEXT_INGAME_TOTALPOINTS
    "b",                                                                # 101 TEXT_HIGHSCORES_UNITPOINTS
    "Jon",                                                              # 102 TEXT_INGAME_LIVES
    "Yangi rekord",                                                     # 103 TEXT_INGAME_NEWHIGHSCORE
    "Bosqich yakunlandi!",                                              # 104 TEXT_INGAME_LEVELCOMPLETE
    "O'yin tugadi!",                                                    # 105 TEXT_INGAME_GAMEOVER
    "Shaxsiy rekord",                                                   # 106 TEXT_INGAME_OWNHIGHSCORE
    "Mukammal",                                                         # 107 TEXT_INGAME_PERFECT
    "Ballni N\xadGage\xa0Arena-ga yuborasizmi?",                        # 108 TEXT_INGAME_SUBMITHIGHSCORE
    "N\xadGage\xa0Arena-ga kirasizmi?",                                 # 109 TEXT_ARENA_LOGIN
    "N\xadGage\xa0Arena-dan chiqasizmi?",                               # 110 TEXT_ARENA_LOGOUT
    "Muvaffaqiyatli yuborildi",                                         # 111 TEXT_ARENA_SEND_SUCCESS
    "Yuborib bo'lmadi. Qayta urinib ko'rasizmi?",                       # 112 TEXT_ARENA_ERROR_SENDFAILED
    "Iltimos, kuting. Ball yuborilmoqda.",                              # 113 TEXT_LOADING_SENDING
    "Iltimos, kuting. Ballar yuklanmoqda.",                             # 114 TEXT_LOADING_RECEIVING
    "Onlayn rekordlarni ko'rish uchun N\xadGage\xa0Arena-ga ulanishingiz kerak.", # 115
    "Onlayn rekord yuborish uchun N\xadGage\xa0Arena-ga ulanishingiz kerak.",     # 116
    "Harakatlanish uchun ${KEYS_MOVE} dan foydalaning.",                # 117 TEXT_TUTORIAL_MOVE_CONTROLS
    "Sakrash uchun ${KEY_JUMP} dan foydalaning.",                       # 118 TEXT_TUTORIAL_JUMP_CONTROLS
    "Shaklni o'zgartirish uchun ${KEY_FORMCHANGE} dan foydalaning.",    # 119 TEXT_TUTORIAL_FORM
    "To'pni nishonga olish uchun ${KEYS_CANNON} dan foydalaning. Sakrash tugmasi bilan oting.", # 120
    "Tabriklaymiz! Birinchi bonusni yig'ib N\xadGage mukofotini ochdingiz. Mukofotlarni N\xadGage ilovasida ko'rishingiz mumkin.", # 121
    "Yangi bonus bosqichini ochdingiz. Uni o'ynang va ballaringizni ulashing.", # 122
    "Dunyo xaritasida yurish uchun ${KEYS_WORLDMAP} dan foydalaning.",  # 123 TEXT_TUTORIAL_WORLDMAP_CONTROLS
    "Yuklanmoqda...",                                                   # 124 TEXT_LOADING_LOADING
    "Sinov versiyasi tugadi. Ko'proq kontent uchun to'liq versiyani oling.", # 125
    "Tabriklaymiz! Yovuz Gipnotoid mag'lub bo'ldi va Pongpingy dunyosi yana xavfsiz.", # 126 TEXT_END
    "www.bouncegame.com/award",                                         # 127
    "www.bouncegame.com",                                               # 128
    " ",                                                                # 129
    "/",                                                                # 130
    "Sinov",                                                            # 131 TEXT_TRIAL
    "O'yin xotirasi to'ldi!\n\nBoshqa ilovalarni yopib xotirani bo'shating va o'yinni qayta ishga tushiring.", # 132
    "Ma'lumotlar buzilgan. O'chirilsinmi?",                             # 133 TEXT_ERROR_DATACORRUPTED
    "Qurilma xotirasi to'la - ma'lumotlar saqlanmadi.",                 # 134 TEXT_ERROR_OUTOFSAVESPACE
    "Saqlashda ma'lumotlar buzildi. Qayta saqlanmoqda…",                # 135
    "Yuklash muvaffaqiyatsiz tugadi. O'yinni qayta ishga tushirib urinib ko'ring.", # 136
    "Chiqishga ishonchingiz komilmi?",                                  # 137 TEXT_EXIT_CONFIRMATION
    "Saqlangan ma'lumotlar buzilgan. Standart sozlamalar tiklandi.",    # 138
    "Bu tugma birikmasiga ${KEYS_INVALID} ruxsat berilmaydi.",          # 139
    "Hammasini his qilish uchun to'liq versiyani oling! ",              # 140
    "turli xil to'p shakllari!",                                        # 141
    "g'ayrioddiy dunyolar!",                                            # 142
]
assert len(UZ_STRINGS) == 143


def ensure_backups():
    os.makedirs(ORIG_DIR, exist_ok=True)
    for fn in [
        "localization.bin",
        "FONT_MENU_MEDIUM.ntx",
        "FONT_MENU_MEDIUM.bin",
        "FONT_MENU_SMALL.ntx",
        "FONT_MENU_SMALL.bin",
    ]:
        dst = os.path.join(ORIG_DIR, fn)
        src = os.path.join(GAME_DIR, fn)
        if not os.path.exists(dst):
            shutil.copy2(src, dst)


def get_glyph_pixels(pix, stride, gx, gy, gw, gh):
    return [list(pix[(gy + r) * stride + gx : (gy + r) * stride + gx + gw]) for r in range(gh)]


def make_empty(gw, gh):
    return [[0] * gw for _ in range(gh)]


def blit(dst, src, ox, oy, pal_alpha):
    """Alpha-aware blit of src onto dst at (ox, oy): higher alpha/brightness wins."""
    dh, dw = len(dst), len(dst[0])
    sh, sw = len(src), len(src[0])
    for r in range(sh):
        dr = oy + r
        if dr < 0 or dr >= dh:
            continue
        for c in range(sw):
            dc = ox + c
            if dc < 0 or dc >= dw:
                continue
            sp = src[r][c]
            if sp == 0:
                continue
            dp = dst[dr][dc]
            if dp == 0 or pal_alpha[sp] >= pal_alpha[dp]:
                dst[dr][dc] = sp


def find_bright_and_outline(pal):
    """Find best solid white index and solid dark-outline index from ARGB4444 palette."""
    white_idx = len(pal) - 1
    outline_idx = 1
    best_out = 999999
    for i, c in enumerate(pal):
        if i == 0:
            continue
        a = (c >> 12) & 0xF
        r = (c >> 8) & 0xF
        g = (c >> 4) & 0xF
        b = c & 0xF
        if a >= 0xC:
            lum = r + g + b
            if lum < best_out:
                best_out = lum
                outline_idx = i
    return white_idx, outline_idx


def draw_breve(w_accent, h_accent, white_idx, outline_idx, thick):
    """Draw a clean U-shaped breve (˘) with dark outline + white interior."""
    grid = make_empty(w_accent, h_accent)
    # 1. White curve
    cx = (w_accent - 1) * 0.5
    rx = max(1.5, (w_accent - 2) * 0.42)
    mask = [[0] * w_accent for _ in range(h_accent)]
    for x in range(1, w_accent - 1):
        nx = (x - cx) / rx
        if abs(nx) <= 1.05:
            # parabola: lowest in center, raised at ends
            y_f = (h_accent - 2) - (1.0 - min(1.0, nx * nx)) * (h_accent - 3)
            # Invert so center is lower (U shape): ends near y=1, center near y=h_accent-2
            y_f = 1.0 + (1.0 - min(1.0, nx * nx)) * max(1.0, (h_accent - 3.0))
            yi = int(round(y_f))
            for dy in range(thick):
                yy = yi + dy
                if 1 <= yy < h_accent - 1:
                    mask[yy][x] = 1
    # 2. Outline around mask
    for r in range(h_accent):
        for c in range(w_accent):
            if mask[r][c]:
                grid[r][c] = white_idx
            else:
                # 8-neighbor check
                near = False
                for dr in (-1, 0, 1):
                    for dc in (-1, 0, 1):
                        rr, cc = r + dr, c + dc
                        if 0 <= rr < h_accent and 0 <= cc < w_accent and mask[rr][cc]:
                            near = True
                            break
                    if near:
                        break
                if near:
                    grid[r][c] = outline_idx
    return grid


def scale_nearest(src, new_w, new_h):
    sh, sw = len(src), len(src[0])
    dst = make_empty(new_w, new_h)
    for r in range(new_h):
        sr = min(sh - 1, int(r * sh / new_h))
        for c in range(new_w):
            sc = min(sw - 1, int(c * sw / new_w))
            dst[r][c] = src[sr][sc]
    return dst


def patch_font(base_name):
    ntx_src = os.path.join(ORIG_DIR, f"{base_name}.ntx")
    bin_src = os.path.join(ORIG_DIR, f"{base_name}.bin")
    ntx_dst = os.path.join(GAME_DIR, f"{base_name}.ntx")
    bin_dst = os.path.join(GAME_DIR, f"{base_name}.bin")

    with open(ntx_src, "rb") as f:
        ntx = bytearray(f.read())
    with open(bin_src, "rb") as f:
        fb = bytearray(f.read())

    magic, w, h, fmt, npal = struct.unpack_from("<HHHHH", ntx, 0)
    pal_off = 14
    pix_off = 14 + npal * 2
    pal = [struct.unpack_from("<H", ntx, pal_off + i * 2)[0] for i in range(npal)]
    # Sort key for alpha-aware blitting: alpha*16 + brightness
    pal_score = [(((c >> 12) & 0xF) * 48 + ((c >> 8) & 0xF) + ((c >> 4) & 0xF) + (c & 0xF)) for c in pal]
    white_idx, outline_idx = find_bright_and_outline(pal)
    pix = ntx[pix_off:]

    ng, lh, bl, pad = struct.unpack_from(">HHHh", fb, 0)
    glyphs = [struct.unpack_from(">HHHHHH", fb, 8 + i * 12) for i in range(ng)]
    gmap = {cp: (gx, gy, gw, gh, yoff) for cp, gx, gy, gw, gh, yoff in glyphs}

    def gpix(ch):
        gx, gy, gw, gh, yoff = gmap[ord(ch)]
        return get_glyph_pixels(pix, w, gx, gy, gw, gh), gw, gh, yoff

    is_med = (base_name == "FONT_MENU_MEDIUM")

    # Reference glyphs
    pC, wC, hC, yC = gpix("C")
    pE, wE, hE, yE = gpix("E")
    pe, we, he, ye = gpix("e")
    pG, wG, hG, yG = gpix("G")
    pg, wg, hg, yg = gpix("g")
    pI, wI, hI, yI = gpix("I")
    pi, wi, hi, yi = gpix("i")
    pO, wO, hO, yO = gpix("O")
    pS, wS, hS, yS = gpix("S")
    ps, ws, hs, ys = gpix("s")
    pc_ced, w_cc, h_cc, y_cc = gpix("ç")
    pU_dia, w_Ud, h_Ud, y_Ud = gpix("Ü")

    # Extract cedilla tail from bottom of 'ç'
    ced_h = 4 if is_med else 3
    ced = pc_ced[h_cc - ced_h :]

    # Extract diaeresis (¨) from top of 'Ü'
    dia_h = 4 if is_med else 3
    dia = pU_dia[:dia_h]

    # Extract dot from top of 'i'
    dot_h = 4 if is_med else 3
    dot = pi[:dot_h]

    # Build breve (˘)
    breve_w = 10 if is_med else 6
    breve_h = 5 if is_med else 4
    breve = draw_breve(breve_w, breve_h, white_idx, outline_idx, 2 if is_med else 1)

    new_glyphs = []

    # 1. Ç (U+00C7): C + cedilla below
    g_Ch = make_empty(wC, hC + (2 if is_med else 2))
    blit(g_Ch, pC, 0, 0, pal_score)
    blit(g_Ch, ced, (wC - w_cc) // 2, len(g_Ch) - ced_h, pal_score)
    new_glyphs.append((0x00C7, g_Ch, yC))

    # 2. Ö (U+00D6): O + diaeresis above
    add_top = 3 if is_med else 2
    g_Oe = make_empty(wO, hO + add_top)
    blit(g_Oe, pO, 0, add_top, pal_score)
    blit(g_Oe, dia, (wO - w_Ud) // 2, 0, pal_score)
    new_glyphs.append((0x00D6, g_Oe, yO + add_top))

    # 3. Ş (U+015E): S + cedilla below
    g_Sh = make_empty(wS, hS + (2 if is_med else 2))
    blit(g_Sh, pS, 0, 0, pal_score)
    blit(g_Sh, ced, (wS - w_cc) // 2, len(g_Sh) - ced_h, pal_score)
    new_glyphs.append((0x015E, g_Sh, yS))

    # 4. ş (U+015F): s + cedilla below
    g_sh = make_empty(ws, hs + (3 if is_med else 2))
    blit(g_sh, ps, 0, 0, pal_score)
    blit(g_sh, ced, (ws - w_cc) // 2, len(g_sh) - ced_h, pal_score)
    new_glyphs.append((0x015F, g_sh, ys))

    # 5. İ (U+0130): I + dot above
    dot_add = 3 if is_med else 2
    g_Idot = make_empty(wI, hI + dot_add)
    blit(g_Idot, pI, 0, dot_add, pal_score)
    blit(g_Idot, dot, (wI - wi) // 2, 0, pal_score)
    new_glyphs.append((0x0130, g_Idot, yI + dot_add))

    # 6. ı (U+0131): i without the top dot
    cut_rows = 4 if is_med else 2
    g_idotless = [row[:] for row in pi[cut_rows:]]
    new_glyphs.append((0x0131, g_idotless, yi - cut_rows))

    # 7. ə (U+0259): 180-degree rotated 'e'
    g_schwa = [row[::-1] for row in pe[::-1]]
    new_glyphs.append((0x0259, g_schwa, ye))

    # 8. Ə (U+018F): cap-height 180-degree rotated 'e'
    g_Schwa = scale_nearest(g_schwa, wE, hE)
    new_glyphs.append((0x018F, g_Schwa, yE))

    # 9. Ğ (U+011E): G + breve above
    br_add_cap = 3 if is_med else 2
    g_Gh = make_empty(wG, hG + br_add_cap)
    blit(g_Gh, pG, 0, br_add_cap, pal_score)
    blit(g_Gh, breve, (wG - breve_w) // 2, 0, pal_score)
    new_glyphs.append((0x011E, g_Gh, yG + br_add_cap))

    # 10. ğ (U+011F): g + breve above
    br_add_low = 3 if is_med else 2
    g_gh = make_empty(wg, hg + br_add_low)
    blit(g_gh, pg, 0, br_add_low, pal_score)
    blit(g_gh, breve, (wg - breve_w) // 2, 0, pal_score)
    new_glyphs.append((0x011F, g_gh, yg + br_add_low))

    # 11. " (U+0022): double apostrophe side-by-side
    p_ap, w_ap, h_ap, y_ap = gpix("'")
    ap_step = 4 if is_med else 2
    g_dq = make_empty(w_ap + ap_step, h_ap)
    blit(g_dq, p_ap, 0, 0, pal_score)
    blit(g_dq, p_ap, ap_step, 0, pal_score)
    new_glyphs.append((0x0022, g_dq, y_ap))

    # 12. _ (U+005F): hyphen lowered to baseline
    p_hy, w_hy, h_hy, y_hy = gpix("-")
    g_us = [row[:] for row in p_hy]
    new_glyphs.append((0x005F, g_us, 1 if is_med else -2))

    # Pack new glyphs into a new bottom strip of the .ntx atlas
    strip_h = max(len(g) for _, g, _ in new_glyphs) + 2
    new_h = h + strip_h
    new_pix = bytearray(pix) + bytearray(w * strip_h)

    cur_x = 1
    cur_y = h + 1
    out_glyphs = list(glyphs)
    for cp, g, yoff in new_glyphs:
        gh = len(g)
        gw = len(g[0])
        if cur_x + gw >= w:
            new_h += strip_h
            new_pix += bytearray(w * strip_h)
            cur_x = 1
            cur_y += strip_h
        for r in range(gh):
            for c in range(gw):
                new_pix[(cur_y + r) * w + (cur_x + c)] = g[r][c]
        out_glyphs.append((cp, cur_x, cur_y, gw, gh, yoff))
        cur_x += gw + 2

    # Write updated .ntx
    out_ntx = bytearray(ntx[:pix_off]) + new_pix
    struct.pack_into("<H", out_ntx, 4, new_h)
    with open(ntx_dst, "wb") as f:
        f.write(out_ntx)

    # Write updated .bin
    out_fb = bytearray(struct.pack(">HHHh", len(out_glyphs), lh, bl, pad))
    for cp, gx, gy, gw, gh, yoff in out_glyphs:
        out_fb += struct.pack(">HHHHHH", cp, gx, gy, gw, gh, yoff & 0xFFFF)
    with open(bin_dst, "wb") as f:
        f.write(out_fb)

    print(f"Patched {base_name}: h {h}->{new_h}, glyphs {ng}->{len(out_glyphs)}")


def patch_localization():
    loc_src = os.path.join(ORIG_DIR, "localization.bin")
    loc_dst = os.path.join(GAME_DIR, "localization.bin")
    with open(loc_src, "rb") as f:
        loc = f.read()

    cnt = struct.unpack_from(">H", loc, 0)[0]
    assert cnt == 143
    pos = 4
    keys = []
    for _ in range(cnt):
        l = struct.unpack_from(">H", loc, pos)[0]
        pos += 2
        keys.append(loc[pos : pos + l].decode("utf-8"))
        pos += l

    nlangs = struct.unpack_from(">H", loc, pos)[0]
    pos += 2
    lang_ids = [struct.unpack_from(">H", loc, pos + i * 2)[0] for i in range(nlangs)]
    pos += nlangs * 2
    lang_names = []
    for _ in range(nlangs):
        l = struct.unpack_from(">H", loc, pos)[0]
        pos += 2
        lang_names.append(loc[pos : pos + l].decode("utf-8"))
        pos += l
    offsets = [struct.unpack_from(">I", loc, pos + i * 4)[0] for i in range(nlangs)]
    pos += nlangs * 4
    str_data = loc[pos:]

    # Rewrite key[17] (MI_MAIN_NGAGE) in all existing languages to "Port Settings"
    # so the repurposed menu item looks natural in every language.
    PORT_SETTINGS_BY_ID = {
        0: "Port Settings",       # English
        1: "Paramètres port",     # Français
        3: "Impostazioni port",   # Italiano
        2: "Port-Optionen",       # Deutsch
        4: "Ajustes port",        # Español
        20: "Port Settings",      # 简体中文
        73: "Port Settings",      # 繁體中文
    }
    PORT_CREDIT_PREFIX = (
        'Game Ported and Enhanced by Murad Mirzəyev. '
        'If you found a problem please let me know in Discord: "dark_green"\n\n\n\n\n\n'
    )
    rebuilt_blocks = []
    for li in range(nlangs):
        p = offsets[li]
        blk = bytearray()
        for ki in range(cnt):
            l = struct.unpack_from(">H", str_data, p)[0]
            p += 2
            s_bytes = str_data[p : p + l]
            p += l
            if ki == 17 and lang_ids[li] in PORT_SETTINGS_BY_ID:
                s_bytes = PORT_SETTINGS_BY_ID[lang_ids[li]].encode("utf-8")
            elif ki == 27:
                s_bytes = PORT_CREDIT_PREFIX.encode("utf-8") + s_bytes
            blk += struct.pack(">H", len(s_bytes)) + s_bytes
        rebuilt_blocks.append(bytes(blk))

    # Encode Azerbaijani & Uzbek string blocks
    for strs in (AZ_STRINGS, UZ_STRINGS):
        blk = bytearray()
        for ki, s in enumerate(strs):
            if ki == 27:
                s = PORT_CREDIT_PREFIX + s
            b = s.encode("utf-8")
            blk += struct.pack(">H", len(b)) + b
        rebuilt_blocks.append(bytes(blk))

    # Rebuild localization.bin with Azerbaijani and Uzbek appended
    new_lang_ids = lang_ids + [AZ_LANG_ID, UZ_LANG_ID]
    new_lang_names = lang_names + ["Azərbaycanca", "O'zbekcha"]
    new_offsets = []
    new_str_data = bytearray()
    for blk in rebuilt_blocks:
        new_offsets.append(len(new_str_data))
        new_str_data += blk

    out = bytearray()
    out += struct.pack(">HH", cnt, 0)
    for k in keys:
        kb = k.encode("utf-8")
        out += struct.pack(">H", len(kb)) + kb
    out += struct.pack(">H", len(new_lang_ids))
    for lid in new_lang_ids:
        out += struct.pack(">H", lid)
    for ln in new_lang_names:
        lb = ln.encode("utf-8")
        out += struct.pack(">H", len(lb)) + lb
    for off in new_offsets:
        out += struct.pack(">I", off)
    out += new_str_data

    with open(loc_dst, "wb") as f:
        f.write(out)

    # Verify every character in AZ_STRINGS is covered by FONT_MENU_MEDIUM.bin
    with open(os.path.join(GAME_DIR, "FONT_MENU_MEDIUM.bin"), "rb") as f:
        fb = f.read()
    ng = struct.unpack_from(">H", fb, 0)[0]
    avail = {struct.unpack_from(">H", fb, 8 + i * 12)[0] for i in range(ng)}
    missing = set()
    for s in AZ_STRINGS + UZ_STRINGS:
        for ch in s:
            if ch in ("\n", "\r") or ord(ch) in avail:
                continue
            missing.add((ch, hex(ord(ch))))
    # Ignore placeholder braces ${...} which are substituted at runtime
    missing = {m for m in missing if m[0] not in ("$", "{", "}", "_")}
    print(f"Patched localization.bin: {nlangs}->{len(new_lang_ids)} languages, size {len(loc)}->{len(out)}, missing_glyphs={missing}")


if __name__ == "__main__":
    ensure_backups()
    patch_font("FONT_MENU_MEDIUM")
    patch_font("FONT_MENU_SMALL")
    patch_localization()
