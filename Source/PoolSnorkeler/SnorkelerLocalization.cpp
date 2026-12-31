// Underwater Hockey - the translated strings and the language setting (see SnorkelerLocalization.h).

#include "SnorkelerLocalization.h"
#include "PoolSnorkeler.h"

#include "HAL/PlatformMisc.h"
#include "Misc/ConfigCacheIni.h"

namespace
{
	// Names are distinctive because UBT unity-builds the module into one translation unit (see the note
	// in SnorkelerHUD.cpp).
	const TCHAR* const SnorkelerLocalizationSection = TEXT("/Script/PoolSnorkeler.SnorkelerLocalization");
	const TCHAR* const SnorkelerLocalizationKey = TEXT("Language");

	constexpr int32 SnorkelerLanguageCount = static_cast<int32>(ESnorkelerLanguage::Count);

	struct FSnorkelerTextRow
	{
		ESnorkelerText Id;
		const TCHAR* Text[SnorkelerLanguageCount];
	};

	// One row per ESnorkelerText, in enum order. Columns follow ESnorkelerLanguage:
	//   English, French, Spanish, German, Dutch, Italian, Portuguese, Turkish, Japanese, Chinese (Simplified).
	// The macro takes exactly ten strings, so a missing translation does not compile.
	//
	// Conventions: labels drawn in capitals are written in capitals here (Turkish needs its own dotted
	// capital I, which FString::ToUpper would get wrong); French and Brazilian Portuguese address the
	// player formally (vous / você), the rest informally; "Short" strings are the forms used inside the
	// home page's one-line summaries; {0}, {1} are FString::Format arguments. Position abbreviations
	// (CF, LW ...) and formation names (2-3-1) are the sport's international notation and stay as they are.
	#define SNORKELER_TEXT_ROW(Id, En, Fr, Es, De, Nl, It, Pt, Tr, Ja, Zh) \
		{ ESnorkelerText::Id, { TEXT(En), TEXT(Fr), TEXT(Es), TEXT(De), TEXT(Nl), TEXT(It), TEXT(Pt), TEXT(Tr), TEXT(Ja), TEXT(Zh) } }

	constexpr FSnorkelerTextRow SnorkelerTextRows[] =
	{
		// ---- teams, games, HUD --------------------------------------------------------------------
		SNORKELER_TEXT_ROW(TeamWhite, "WHITE", "BLANCS", "BLANCO", "WEISS", "WIT", "BIANCHI", "BRANCO", "BEYAZ", "白", "白队"),
		SNORKELER_TEXT_ROW(TeamBlack, "BLACK", "NOIRS", "NEGRO", "SCHWARZ", "ZWART", "NERI", "PRETO", "SİYAH", "黒", "黑队"),
		SNORKELER_TEXT_ROW(WhiteScores, "WHITE SCORES", "LES BLANCS MARQUENT", "GOL DEL BLANCO", "TOR FÜR WEISS", "WIT SCOORT", "SEGNANO I BIANCHI", "GOL DO BRANCO", "BEYAZ GOL ATTI", "白チームの得点", "白队得分"),
		SNORKELER_TEXT_ROW(BlackScores, "BLACK SCORES", "LES NOIRS MARQUENT", "GOL DEL NEGRO", "TOR FÜR SCHWARZ", "ZWART SCOORT", "SEGNANO I NERI", "GOL DO PRETO", "SİYAH GOL ATTI", "黒チームの得点", "黑队得分"),
		SNORKELER_TEXT_ROW(SetupFreeSwim, "FREE SWIM", "JEU LIBRE", "JUEGO LIBRE", "FREIES SPIEL", "VRIJ SPEL", "GIOCO LIBERO", "JOGO LIVRE", "SERBEST OYUN", "フリープレー", "自由练习"),
		SNORKELER_TEXT_ROW(SetupOneVOne, "1 v 1", "1 CONTRE 1", "1 VS 1", "1 GEGEN 1", "1 TEGEN 1", "1 CONTRO 1", "1 CONTRA 1", "1'e 1", "1対1", "1对1"),
		SNORKELER_TEXT_ROW(SetupThreeVThree, "3 v 3", "3 CONTRE 3", "3 VS 3", "3 GEGEN 3", "3 TEGEN 3", "3 CONTRO 3", "3 CONTRA 3", "3'e 3", "3対3", "3对3"),
		SNORKELER_TEXT_ROW(SetupSixVSix, "6 v 6", "6 CONTRE 6", "6 VS 6", "6 GEGEN 6", "6 TEGEN 6", "6 CONTRO 6", "6 CONTRA 6", "6'ya 6", "6対6", "6对6"),
		SNORKELER_TEXT_ROW(Versus, "v", "contre", "vs", "gegen", "tegen", "contro", "x", "vs", "対", "对"),
		SNORKELER_TEXT_ROW(HudAir, "AIR", "AIR", "AIRE", "LUFT", "LUCHT", "ARIA", "AR", "HAVA", "息", "气息"),
		SNORKELER_TEXT_ROW(HudSurfaceReadout, "surface", "surface", "superficie", "Oberfläche", "oppervlak", "superficie", "superfície", "yüzeyde", "水面", "水面"),
		SNORKELER_TEXT_ROW(HudSurfaceWarning, "SURFACE!", "REMONTEZ !", "¡SUBE!", "AUFTAUCHEN!", "BOVENKOMEN!", "RISALI!", "SUBA!", "YÜZEYE ÇIK!", "浮上して！", "快浮上！"),
		SNORKELER_TEXT_ROW(HudFlick, "FLICK", "FLICK", "FLICK", "FLICK", "FLICK", "FLICK", "FLICK", "FIRLAT", "フリック", "挑射"),
		SNORKELER_TEXT_ROW(HudGoal, "GOAL", "BUT", "GOL", "TOR", "DOELPUNT", "GOL", "GOL", "GOL", "ゴール", "进球"),
		SNORKELER_TEXT_ROW(HudGoalDetail, "Swim back to your wall for the restart", "Regagnez votre mur pour la reprise", "Vuelve a tu pared para la reanudación", "Schwimm zurück an deine Wand für den Neustart", "Zwem terug naar je muur voor de herstart", "Torna alla tua parete per la ripresa", "Nade de volta para a sua parede para o reinício", "Yeniden başlama için duvarına dön", "再開に向けて自陣の壁へ戻ってください", "游回己方池壁，准备重新开球"),
		SNORKELER_TEXT_ROW(HudReady, "READY", "PRÊTS", "LISTOS", "BEREIT", "KLAAR", "PRONTI", "PRONTOS", "HAZIR", "用意", "准备"),
		SNORKELER_TEXT_ROW(HudReadyDetail, "Wait for the buzzer", "Attendez le signal sonore", "Espera la señal acústica", "Warte auf das Signal", "Wacht op het signaal", "Aspetta il segnale acustico", "Aguarde o sinal sonoro", "Başlama sinyalini bekle", "ブザーを待ってください", "等待开始信号"),
		SNORKELER_TEXT_ROW(HudPlay, "PLAY!", "JOUEZ !", "¡A JUGAR!", "LOS!", "SPELEN!", "VIA!", "JOGUEM!", "BAŞLA!", "プレー！", "开始！"),
		SNORKELER_TEXT_ROW(TouchSprint, "SPRINT", "SPRINT", "SPRINT", "SPRINT", "SPRINT", "SCATTO", "ARRANCADA", "SPRİNT", "ダッシュ", "冲刺"),
		SNORKELER_TEXT_ROW(TouchDive, "DIVE", "PLONGER", "BAJAR", "TAUCHEN", "DUIKEN", "GIÙ", "DESCER", "DAL", "潜る", "下潜"),
		SNORKELER_TEXT_ROW(TouchRise, "RISE", "MONTER", "SUBIR", "HOCH", "OMHOOG", "SU", "SUBIR", "ÇIK", "浮上", "上浮"),
		SNORKELER_TEXT_ROW(TouchStick, "STICK", "CROSSE", "STICK", "SCHLÄGER", "STICK", "STECCA", "TACO", "SOPA", "スティック", "球杆"),
		SNORKELER_TEXT_ROW(HudBoost, "BOOST", "BOOST", "IMPULSO", "BOOST", "BOOST", "BOOST", "IMPULSO", "TAKVİYE", "ブースト", "加成"),
		SNORKELER_TEXT_ROW(HudSubbedOff, "SUBBED OFF", "REMPLACÉ", "SUSTITUIDO", "AUSGEWECHSELT", "GEWISSELD", "SOSTITUITO", "SUBSTITUÍDO", "OYUNDAN ÇIKTIN", "交代中", "已被换下"),
		SNORKELER_TEXT_ROW(HudSubbedOffDetail, "Use the stick button to call your sub back", "Utilisez le bouton de crosse pour rappeler votre remplaçant", "Usa el botón del stick para pedir el cambio", "Drück die Schlägertaste, um deinen Wechselspieler zu rufen", "Gebruik de stickknop om je wissel terug te roepen", "Usa il tasto della stecca per richiamare il cambio", "Use o botão do taco para chamar a troca", "Yedeğini çağırmak için sopa tuşunu kullan", "スティックボタンで交代選手を呼び戻します", "按球杆键召回替补队员"),
		SNORKELER_TEXT_ROW(HudSubCalled, "SUB CALLED", "REMPLAÇANT APPELÉ", "CAMBIO PEDIDO", "WECHSEL ANGEFORDERT", "WISSEL GEVRAAGD", "CAMBIO CHIAMATO", "TROCA PEDIDA", "YEDEK ÇAĞRILDI", "交代を要請", "已呼叫换人"),
		SNORKELER_TEXT_ROW(HudSubCalledDetail, "Your sub is {0} m from the box", "Votre remplaçant est à {0} m de la zone", "Tu cambio está a {0} m de la zona", "Dein Wechselspieler ist {0} m vom Wechselraum entfernt", "Je wissel is {0} m van het wisselvak", "Il tuo cambio è a {0} m dall’area", "Sua troca está a {0} m da área", "Yedeğin alana {0} m uzakta", "交代選手はエリアまであと {0} m", "替补队员距离换人区 {0} m"),
		SNORKELER_TEXT_ROW(HudSubOnTheWay, "Your sub is on the way", "Votre remplaçant arrive", "Tu cambio está en camino", "Dein Wechselspieler ist unterwegs", "Je wissel is onderweg", "Il tuo cambio sta arrivando", "Sua troca está a caminho", "Yedeğin yolda", "交代選手が向かっています", "替补队员正在赶来"),
		SNORKELER_TEXT_ROW(HudYoureUp, "YOU’RE UP", "À VOUS", "TE TOCA", "DU BIST DRAN", "JIJ BENT AAN DE BEURT", "TOCCA A TE", "SUA VEZ", "SIRA SENDE", "出番です", "轮到你了"),
		SNORKELER_TEXT_ROW(HudYoureUpDetail, "Swim out of the box to rejoin the game", "Sortez de la zone pour revenir en jeu", "Sal de la zona para volver al juego", "Schwimm aus dem Wechselraum, um wieder mitzuspielen", "Zwem het wisselvak uit om weer mee te doen", "Esci dall’area per tornare in gioco", "Saia da área para voltar ao jogo", "Oyuna dönmek için alandan çık", "エリアから泳ぎ出て試合に戻ります", "游出换人区即可重新上场"),
		SNORKELER_TEXT_ROW(TouchCallSubTop, "CALL", "APPELER", "PEDIR", "SPIELER", "VRAAG", "CHIAMA", "PEDIR", "YEDEK", "交代を", "呼叫"),
		SNORKELER_TEXT_ROW(TouchCallSubBottom, "SUB", "REMPLAÇANT", "CAMBIO", "WECHSELN", "WISSEL", "CAMBIO", "TROCA", "ÇAĞIR", "呼ぶ", "换人"),

		// ---- menu, shared -------------------------------------------------------------------------
		SNORKELER_TEXT_ROW(MenuBack, "BACK", "RETOUR", "VOLVER", "ZURÜCK", "TERUG", "INDIETRO", "VOLTAR", "GERİ", "戻る", "返回"),
		SNORKELER_TEXT_ROW(MenuCurrent, "CURRENT", "ACTUEL", "ACTUAL", "AKTIV", "HUIDIG", "ATTUALE", "ATUAL", "SEÇİLİ", "選択中", "当前"),
		SNORKELER_TEXT_ROW(MenuPlaying, "PLAYING", "EN COURS", "EN JUEGO", "LÄUFT", "BEZIG", "IN CORSO", "EM JOGO", "OYNANIYOR", "プレー中", "进行中"),
		SNORKELER_TEXT_ROW(MenuChangesApply, "Changes apply right away", "Les changements s’appliquent aussitôt", "Los cambios se aplican al instante", "Änderungen gelten sofort", "Wijzigingen gelden meteen", "Le modifiche valgono subito", "As mudanças valem na hora", "Değişiklikler hemen uygulanır", "変更はすぐに反映されます", "更改立即生效"),
		SNORKELER_TEXT_ROW(MenuChangesApplyCourtNext, "Changes apply right away (Pool / Court: next game)", "Changements immédiats (Bassin / Terrain : partie suivante)", "Los cambios se aplican al instante (Piscina / Campo: siguiente partida)", "Änderungen gelten sofort (Becken / Feld: nächstes Spiel)", "Wijzigingen gelden meteen (Bad / Veld: volgend spel)", "Le modifiche valgono subito (Vasca / Campo: prossima partita)", "As mudanças valem na hora (Piscina / Quadra: próximo jogo)", "Değişiklikler hemen uygulanır (Havuz / Saha: sonraki oyun)", "変更はすぐ反映（プール・コートは次回から）", "更改立即生效（泳池/场地于下局生效）"),

		// ---- home / pause page --------------------------------------------------------------------
		SNORKELER_TEXT_ROW(HomeWordmarkTop, "UNDERWATER", "HOCKEY", "HOCKEY", "UNTERWASSER", "ONDERWATER", "HOCKEY", "HÓQUEI", "SUALTI", "水中", "水下"),
		SNORKELER_TEXT_ROW(HomeWordmarkBottom, "HOCKEY", "SUBAQUATIQUE", "SUBACUÁTICO", "HOCKEY", "HOCKEY", "SUBACQUEO", "SUBAQUÁTICO", "HOKEYİ", "ホッケー", "曲棍球"),
		SNORKELER_TEXT_ROW(HomeEyebrow, "INTERNATIONAL RULES, 25 x 15 M COURT", "RÈGLES INTERNATIONALES, TERRAIN DE 25 x 15 M", "REGLAS INTERNACIONALES, CAMPO DE 25 x 15 M", "INTERNATIONALE REGELN, SPIELFELD 25 x 15 M", "INTERNATIONALE REGELS, VELD VAN 25 x 15 M", "REGOLE INTERNAZIONALI, CAMPO DA 25 x 15 M", "REGRAS INTERNACIONAIS, QUADRA DE 25 x 15 M", "ULUSLARARASI KURALLAR, 25 x 15 M SAHA", "国際ルール、25 x 15 M コート", "国际规则，25 x 15 米场地"),
		SNORKELER_TEXT_ROW(HomeSubtitle, "Choose a game to start", "Choisissez une partie", "Elige un juego para empezar", "Wähle ein Spiel", "Kies een spel om te beginnen", "Scegli una partita", "Escolha um jogo para começar", "Başlamak için bir oyun seç", "ゲームを選んでください", "选择比赛模式开始"),
		SNORKELER_TEXT_ROW(HomePaused, "PAUSED", "EN PAUSE", "EN PAUSA", "PAUSIERT", "GEPAUZEERD", "IN PAUSA", "PAUSADO", "DURAKLATILDI", "一時停止中", "已暂停"),
		SNORKELER_TEXT_ROW(HomeResume, "RESUME", "REPRENDRE", "CONTINUAR", "FORTSETZEN", "HERVATTEN", "RIPRENDI", "CONTINUAR", "DEVAM ET", "再開", "继续"),
		SNORKELER_TEXT_ROW(HomeEndGame, "END GAME", "QUITTER LA PARTIE", "TERMINAR PARTIDA", "SPIEL BEENDEN", "SPEL STOPPEN", "TERMINA PARTITA", "ENCERRAR JOGO", "OYUNU BİTİR", "ゲーム終了", "结束比赛"),
		SNORKELER_TEXT_ROW(HomeEndGameArmed, "TAP AGAIN TO END", "TOUCHEZ ENCORE POUR QUITTER", "TOCA DE NUEVO PARA TERMINAR", "ZUM BEENDEN NOCHMAL TIPPEN", "TIK NOG EEN KEER OM TE STOPPEN", "TOCCA DI NUOVO PER TERMINARE", "TOQUE DE NOVO PARA ENCERRAR", "BİTİRMEK İÇİN TEKRAR DOKUN", "もう一度タップで終了", "再次点按以结束"),
		SNORKELER_TEXT_ROW(HomeEndGameArmedDetail, "This game will be lost", "Cette partie sera perdue", "Se perderá esta partida", "Dieses Spiel geht verloren", "Dit spel gaat verloren", "Questa partita andrà persa", "Este jogo será perdido", "Bu oyun kaybolacak", "このゲームは失われます", "本场比赛将被放弃"),
		SNORKELER_TEXT_ROW(HomeFreeSwimDetail, "Just you, the puck and the goals", "Juste vous, le palet et les buts", "Solo tú, el disco y las porterías", "Nur du, der Puck und die Tore", "Alleen jij, de puck en de doelen", "Solo tu, il disco e le porte", "Só você, o disco e os gols", "Sadece sen, pak ve kaleler", "あなたとパックとゴールだけ", "只有你、球和球门"),
		SNORKELER_TEXT_ROW(HomeFreeSwimCaption, "solo practice", "entraînement solo", "práctica en solitario", "Solo-Training", "solo oefenen", "allenamento da solo", "treino solo", "tek başına antrenman", "ひとりで練習", "单人练习"),
		SNORKELER_TEXT_ROW(HomeOneVOneDetail, "One opponent, three water referees", "Un adversaire, trois arbitres aquatiques", "Un rival, tres árbitros en el agua", "Ein Gegner, drei Wasserschiedsrichter", "Eén tegenstander, drie waterscheidsrechters", "Un avversario, tre arbitri in acqua", "Um adversário, três árbitros na água", "Bir rakip, üç su hakemi", "相手1人、水中審判3人", "一名对手，三名水中裁判"),
		SNORKELER_TEXT_ROW(HomeThreeVThreeDetail, "You and two teammates against three", "Vous et deux coéquipiers contre trois", "Tú y dos compañeros contra tres", "Du und zwei Mitspieler gegen drei", "Jij en twee teamgenoten tegen drie", "Tu e due compagni contro tre", "Você e dois colegas contra três", "Sen ve iki takım arkadaşın, üç rakibe karşı", "あなたと味方2人で3人と対戦", "你和两名队友对阵三人"),
		SNORKELER_TEXT_ROW(HomeSixVSixDetail, "Full teams: you and five against six", "Équipes complètes : vous et cinq contre six", "Equipos completos: tú y cinco contra seis", "Volle Teams: du und fünf gegen sechs", "Volledige teams: jij en vijf tegen zes", "Squadre complete: tu e cinque contro sei", "Times completos: você e cinco contra seis", "Tam kadro: sen ve beş kişi, altı rakibe karşı", "フルチーム：あなたと味方5人で6人と対戦", "完整阵容：你和五名队友对阵六人"),
		SNORKELER_TEXT_ROW(HomeRestartDetail, "Tap to restart with a fresh score", "Touchez pour recommencer à 0-0", "Toca para reiniciar con el marcador a cero", "Tippen für einen Neustart bei 0:0", "Tik om opnieuw te beginnen bij 0-0", "Tocca per ricominciare da 0-0", "Toque para recomeçar do 0 a 0", "Skoru sıfırlayıp baştan başlamak için dokun", "タップで0-0から再スタート", "点按从 0:0 重新开始"),
		SNORKELER_TEXT_ROW(HomeGameSettings, "GAME SETTINGS", "PARAMÈTRES DE JEU", "AJUSTES DEL JUEGO", "SPIELEINSTELLUNGEN", "SPELINSTELLINGEN", "IMPOSTAZIONI DI GIOCO", "CONFIGURAÇÕES DO JOGO", "OYUN AYARLARI", "ゲーム設定", "比赛设置"),
		SNORKELER_TEXT_ROW(HomeSettingsSummary, "{0}, formation {1}", "{0}, dispositif {1}", "{0}, formación {1}", "{0}, Aufstellung {1}", "{0}, opstelling {1}", "{0}, modulo {1}", "{0}, formação {1}", "{0}, {1} dizilişi", "{0}、フォーメーション {1}", "{0}，阵型 {1}"),
		SNORKELER_TEXT_ROW(HomeSettingsSummarySpeed, "{0}, {1}, speed {2}", "{0}, {1}, vitesse {2}", "{0}, {1}, velocidad {2}", "{0}, {1}, Tempo {2}", "{0}, {1}, snelheid {2}", "{0}, {1}, velocità {2}", "{0}, {1}, velocidade {2}", "{0}, {1}, hız {2}", "{0}、{1}、速度 {2}", "{0}，{1}，速度 {2}"),
		SNORKELER_TEXT_ROW(HomePlayer, "PLAYER", "JOUEUR", "JUGADOR", "SPIELER", "SPELER", "GIOCATORE", "JOGADOR", "OYUNCU", "プレーヤー", "球员"),
		SNORKELER_TEXT_ROW(SummaryList, "{0}, {1}, {2}", "{0}, {1}, {2}", "{0}, {1}, {2}", "{0}, {1}, {2}", "{0}, {1}, {2}", "{0}, {1}, {2}", "{0}, {1}, {2}", "{0}, {1}, {2}", "{0}、{1}、{2}", "{0}，{1}，{2}"),

		// ---- GAME SETTINGS page -------------------------------------------------------------------
		SNORKELER_TEXT_ROW(SettingsKeys, "Keys: Arrows / Enter, 1-3 venue, 4 formation, 5 / 6 speed, 7 language, 8 graphics, 0 back", "Touches : Flèches / Entrée, 1-3 lieu, 4 dispositif, 5 / 6 vitesse, 7 langue, 8 graphismes, 0 retour", "Teclas: Flechas / Intro, 1-3 lugar, 4 formación, 5 / 6 velocidad, 7 idioma, 8 gráficos, 0 volver", "Tasten: Pfeile / Enter, 1-3 Spielort, 4 Aufstellung, 5 / 6 Tempo, 7 Sprache, 8 Grafik, 0 zurück", "Toetsen: Pijlen / Enter, 1-3 locatie, 4 opstelling, 5 / 6 snelheid, 7 taal, 8 grafisch, 0 terug", "Tasti: Frecce / Invio, 1-3 luogo, 4 modulo, 5 / 6 velocità, 7 lingua, 8 grafica, 0 indietro", "Teclas: Setas / Enter, 1-3 local, 4 formação, 5 / 6 velocidade, 7 idioma, 8 gráficos, 0 voltar", "Tuşlar: Oklar / Enter, 1-3 mekân, 4 diziliş, 5 / 6 hız, 7 dil, 8 grafik, 0 geri", "キー: 矢印 / Enter、1-3 会場、4 陣形、5 / 6 速度、7 言語、8 グラフィック、0 戻る", "按键：方向键 / Enter，1-3 场地，4 阵型，5 / 6 速度，7 语言，8 画面，0 返回"),
		SNORKELER_TEXT_ROW(SettingsVenue, "VENUE", "LIEU", "LUGAR", "SPIELORT", "LOCATIE", "LUOGO", "LOCAL", "MEKÂN", "会場", "场地"),
		SNORKELER_TEXT_ROW(SettingsFormation, "FORMATION", "DISPOSITIF", "FORMACIÓN", "AUFSTELLUNG", "OPSTELLING", "MODULO", "FORMAÇÃO", "DİZİLİŞ", "フォーメーション", "阵型"),
		SNORKELER_TEXT_ROW(SettingsFormationDetail, "Your team in 3 v 3 and 6 v 6, attacking upward", "Votre équipe en 3 contre 3 et 6 contre 6, attaque vers le haut", "Tu equipo en 3 vs 3 y 6 vs 6, atacando hacia arriba", "Dein Team bei 3 gegen 3 und 6 gegen 6, Angriff nach oben", "Je team bij 3 tegen 3 en 6 tegen 6, aanvallend naar boven", "La tua squadra nel 3 contro 3 e nel 6 contro 6, attacco verso l’alto", "Seu time no 3 contra 3 e no 6 contra 6, atacando para cima", "3'e 3 ve 6'ya 6 maçlarda takımın, yukarı doğru hücum", "3対3と6対6での自チーム（上へ攻撃）", "你的球队在 3对3 和 6对6 中的阵型（向上进攻）"),
		SNORKELER_TEXT_ROW(SettingsLanguage, "LANGUAGE", "LANGUE", "IDIOMA", "SPRACHE", "TAAL", "LINGUA", "IDIOMA", "DİL", "言語", "语言"),
		SNORKELER_TEXT_ROW(SettingsGameSpeed, "GAME SPEED", "VITESSE DU JEU", "VELOCIDAD DE JUEGO", "SPIELTEMPO", "SPELSNELHEID", "VELOCITÀ DI GIOCO", "VELOCIDADE DO JOGO", "OYUN HIZI", "ゲーム速度", "比赛速度"),
		SNORKELER_TEXT_ROW(GameSpeedNormal, "normal", "normale", "normal", "normal", "normaal", "normale", "normal", "normal", "標準", "正常"),
		SNORKELER_TEXT_ROW(GameSpeedSlow, "slow motion", "ralenti", "cámara lenta", "Zeitlupe", "slow motion", "rallentatore", "câmera lenta", "ağır çekim", "スローモーション", "慢动作"),
		SNORKELER_TEXT_ROW(GameSpeedFast, "faster", "plus rapide", "más rápido", "schneller", "sneller", "più veloce", "mais rápido", "daha hızlı", "高速", "加速"),
		SNORKELER_TEXT_ROW(GameSpeedSlowCaption, "SLOW MOTION", "RALENTI", "CÁMARA LENTA", "ZEITLUPE", "SLOW MOTION", "RALLENTATORE", "CÂMERA LENTA", "AĞIR ÇEKİM", "スローモーション", "慢动作"),
		SNORKELER_TEXT_ROW(GameSpeedFastCaption, "FASTER", "PLUS RAPIDE", "MÁS RÁPIDO", "SCHNELLER", "SNELLER", "PIÙ VELOCE", "MAIS RÁPIDO", "DAHA HIZLI", "高速", "加速"),
		SNORKELER_TEXT_ROW(VenueIndoor,"INDOOR POOL", "PISCINE COUVERTE", "PISCINA CUBIERTA", "HALLENBAD", "BINNENBAD", "PISCINA COPERTA", "PISCINA COBERTA", "KAPALI HAVUZ", "屋内プール", "室内泳池"),
		SNORKELER_TEXT_ROW(VenueOutdoor, "OUTDOOR POOL", "PISCINE EXTÉRIEURE", "PISCINA EXTERIOR", "FREIBAD", "BUITENBAD", "PISCINA ALL’APERTO", "PISCINA AO AR LIVRE", "AÇIK HAVUZ", "屋外プール", "露天泳池"),
		SNORKELER_TEXT_ROW(VenueBeach, "BEACH POOL", "PISCINE DE PLAGE", "PISCINA DE PLAYA", "STRANDBAD", "STRANDBAD", "PISCINA IN SPIAGGIA", "PISCINA NA PRAIA", "PLAJ HAVUZU", "ビーチプール", "海滩泳池"),
		SNORKELER_TEXT_ROW(VenueNight, "NIGHT POOL", "PISCINE DE NUIT", "PISCINA NOCTURNA", "NACHTBAD", "AVONDBAD", "PISCINA NOTTURNA", "PISCINA NOTURNA", "GECE HAVUZU", "ナイトプール", "夜间泳池"),
		SNORKELER_TEXT_ROW(VenueNatatorium, "NATATORIUM", "NATATORIUM", "NATATORIO", "UNI-HALLE", "UNI-BAD", "NATATORIO UNI", "NATATÓRIO UNI", "ÜNİVERSİTE", "大学プール", "大学游泳馆"),
		SNORKELER_TEXT_ROW(VenueIndoorShort, "Indoor pool", "Piscine couverte", "Piscina cubierta", "Hallenbad", "Binnenbad", "Piscina coperta", "Piscina coberta", "Kapalı havuz", "屋内プール", "室内泳池"),
		SNORKELER_TEXT_ROW(VenueOutdoorShort, "Outdoor pool", "Piscine extérieure", "Piscina exterior", "Freibad", "Buitenbad", "Piscina all’aperto", "Piscina ao ar livre", "Açık havuz", "屋外プール", "露天泳池"),
		SNORKELER_TEXT_ROW(VenueBeachShort, "Beach pool", "Piscine de plage", "Piscina de playa", "Strandbad", "Strandbad", "Piscina in spiaggia", "Piscina na praia", "Plaj havuzu", "ビーチプール", "海滩泳池"),
		SNORKELER_TEXT_ROW(VenueNightShort, "Night pool", "Piscine de nuit", "Piscina nocturna", "Freibad bei Nacht", "Avondbad", "Piscina notturna", "Piscina à noite", "Gece havuzu", "夜の屋外プール", "夜间露天泳池"),
		SNORKELER_TEXT_ROW(VenueNatatoriumShort, "University natatorium", "Piscine universitaire", "Natatorio universitario", "Uni-Schwimmhalle", "Universiteitsbad", "Natatorio universitario", "Natatório universitário", "Üniversite havuzu", "大学水泳場", "大学游泳馆"),
		SNORKELER_TEXT_ROW(VenueIndoorDetail, "Covered hall, soft light", "Salle couverte, lumière douce", "Recinto cubierto, luz suave", "Halle, sanftes Licht", "Overdekte hal, zacht licht", "Sala coperta, luce mite", "Ginásio coberto, luz suave", "Kapalı salon, yumuşak ışık", "屋根付きホール、やわらかな光", "室内场馆，光线柔和"),
		SNORKELER_TEXT_ROW(VenueOutdoorDetail, "Open air, grass and sky", "Plein air, pelouse et ciel", "Al aire libre, césped y cielo", "Freiluft, Rasen und Himmel", "Buitenlucht, gras en lucht", "All’aperto, prato e cielo", "Ao ar livre, grama e céu", "Açık hava, çim ve gökyüzü", "青空と芝生", "露天，草地和蓝天"),
		SNORKELER_TEXT_ROW(VenueBeachDetail, "Sand, palms and the sea", "Sable, palmiers et mer", "Arena, palmeras y mar", "Sand, Palmen und Meer", "Zand, palmen en zee", "Sabbia, palme e mare", "Areia, coqueiros e mar", "Kum, palmiye ve deniz", "砂浜、ヤシの木、海", "沙滩、棕榈和大海"),
		SNORKELER_TEXT_ROW(VenueNightDetail, "Night sky, glowing pool", "Ciel de nuit, bassin éclairé", "Noche y piscina iluminada", "Nachthimmel, helles Becken", "Avondlucht, verlicht bad", "Cielo notturno, vasca illuminata", "Noite e piscina iluminada", "Gece göğü, ışıklı havuz", "夜空と光るプール", "夜空与发光泳池"),
		SNORKELER_TEXT_ROW(VenueNatatoriumDetail, "Trusses, glass and stands", "Charpente, verre et gradins", "Cerchas, cristal y gradas", "Fachwerk, Glas und Tribüne", "Spanten, glas en tribune", "Capriate, vetro e tribune", "Treliças, vidro e arquibancada", "Çelik çatı, cam ve tribün", "トラス屋根、ガラス壁、観客席", "桁架屋顶、玻璃墙与看台"),
		SNORKELER_TEXT_ROW(SettingsSignal, "SIGNAL", "SIGNAL", "SEÑAL", "SIGNAL", "SIGNAAL", "SEGNALE", "SINAL", "SİNYAL", "合図", "信号"),
		SNORKELER_TEXT_ROW(SettingsPool, "POOL", "BASSIN", "PISCINA", "BECKEN", "BAD", "VASCA", "PISCINA", "HAVUZ", "プール", "泳池"),
		SNORKELER_TEXT_ROW(Pool50m, "50 M", "50 M", "50 M", "50 M", "50 M", "50 M", "50 M", "50 M", "50 M", "50 米"),
		SNORKELER_TEXT_ROW(Pool25m, "25 M", "25 M", "25 M", "25 M", "25 M", "25 M", "25 M", "25 M", "25 M", "25 米"),
		SNORKELER_TEXT_ROW(Pool25mClubOnly, "CLUB (25 m: club only)", "CLUB (25 m : club seul.)", "CLUB (25 m: solo club)", "CLUB (25 m: nur Club)", "CLUB (25 m: alleen club)", "CLUB (25 m: solo club)", "CLUBE (25 m: só clube)", "KULÜP (25 m: sadece kulüp)", "クラブ（25 mはクラブのみ）", "俱乐部（25米池仅俱乐部）"),
		SNORKELER_TEXT_ROW(SettingsCourt, "COURT", "TERRAIN", "CAMPO", "FELD", "VELD", "CAMPO", "CAMPO", "SAHA", "コート", "场地"),
		SNORKELER_TEXT_ROW(CourtStandard, "STANDARD (25x15 m)", "STANDARD (25x15 m)", "ESTÁNDAR (25x15 m)", "STANDARD (25x15 m)", "STANDAARD (25x15 m)", "STANDARD (25x15 m)", "PADRÃO (25x15 m)", "STANDART (25x15 m)", "標準 (25x15 m)", "标准 (25x15 m)"),
		SNORKELER_TEXT_ROW(CourtClub, "CLUB (21x12 m)", "CLUB (21x12 m)", "CLUB (21x12 m)", "CLUB (21x12 m)", "CLUB (21x12 m)", "CLUB (21x12 m)", "CLUBE (21x12 m)", "KULÜP (21x12 m)", "クラブ (21x12 m)", "俱乐部 (21x12 m)"),
		SNORKELER_TEXT_ROW(CourtNextGame, "{0} - NEXT GAME", "{0} - PROCHAIN MATCH", "{0} - SIG. PARTIDO", "{0} - NÄCHSTES SPIEL", "{0} - VOLGENDE", "{0} - PROSSIMA", "{0} - PRÓX. JOGO", "{0} - SONRAKİ MAÇ", "{0} - 次の試合", "{0} - 下一场生效"),
		SNORKELER_TEXT_ROW(SignalBuzzer, "ELECTRONIC BUZZER", "AVERTISSEUR ÉLECTRONIQUE", "ZUMBADOR ELECTRÓNICO", "ELEKTRONISCHER SUMMER", "ELEKTRONISCHE ZOEMER", "CICALINO ELETTRONICO", "BUZINA ELETRÔNICA", "ELEKTRONİK KORNA", "電子ブザー", "电子蜂鸣器"),
		SNORKELER_TEXT_ROW(SignalBuzzerDetail, "Underwater speaker on the pool wall", "Haut-parleur sous-marin sur le mur", "Altavoz sumergido en la pared", "Unterwasserlautsprecher an der Beckenwand", "Onderwaterluidspreker aan de wand", "Altoparlante subacqueo sulla parete", "Alto-falante subaquático na parede", "Havuz duvarında su altı hoparlörü", "プール壁の水中スピーカー", "池壁上的水下扬声器"),
		SNORKELER_TEXT_ROW(SignalPipe, "PIPE", "TUBE", "TUBO", "ROHR", "BUIS", "TUBO", "TUBO", "BORU", "パイプ", "铁管"),
		SNORKELER_TEXT_ROW(SignalPipeDetail, "The deck referee strikes a half-submerged pipe", "L'arbitre de bord frappe un tube à demi immergé", "El árbitro de borde golpea un tubo medio sumergido", "Der Schiedsrichter am Beckenrand schlägt auf ein halb eingetauchtes Rohr", "De scheidsrechter op de kant slaat op een half ondergedompelde buis", "L'arbitro a bordo vasca colpisce un tubo semisommerso", "O árbitro da borda bate num tubo meio submerso", "Havuz kenarındaki hakem yarı batık boruya vurur", "プールサイドの審判が半分沈んだパイプを叩く", "岸上裁判敲击半浸入水中的铁管"),
		SNORKELER_TEXT_ROW(HudSignalStart, "START", "DÉBUT", "INICIO", "START", "START", "VIA", "INÍCIO", "BAŞLA", "開始", "开始"),
		SNORKELER_TEXT_ROW(HudSignalStop, "STOP", "ARRÊT", "ALTO", "STOPP", "STOP", "STOP", "PARAR", "DUR", "停止", "停止"),
		SNORKELER_TEXT_ROW(HomePrivacy, "PRIVACY POLICY", "CONFIDENTIALITÉ", "PRIVACIDAD", "DATENSCHUTZ", "PRIVACY", "PRIVACY", "PRIVACIDADE", "GİZLİLİK", "プライバシー", "隐私政策"),
		SNORKELER_TEXT_ROW(HomeTerms, "TERMS OF USE", "CONDITIONS", "CONDICIONES", "BEDINGUNGEN", "VOORWAARDEN", "CONDIZIONI", "TERMOS DE USO", "KULLANIM ŞARTLARI", "利用規約", "使用条款"),

		// ---- LANGUAGE page ------------------------------------------------------------------------
		SNORKELER_TEXT_ROW(LanguageKeys, "Keys: 1-9 and 0 pick a language, BackSpace back", "Touches : 1-9 et 0 choisissent la langue, Retour arrière pour revenir", "Teclas: 1-9 y 0 eligen el idioma, Retroceso para volver", "Tasten: 1-9 und 0 wählen die Sprache, Rücktaste zurück", "Toetsen: 1-9 en 0 kiezen een taal, Backspace terug", "Tasti: 1-9 e 0 scelgono la lingua, Backspace indietro", "Teclas: 1-9 e 0 escolhem o idioma, Backspace volta", "Tuşlar: 1-9 ve 0 dil seçer, Backspace geri", "キー: 1-9と0で言語を選択、BackSpaceで戻る", "按键：1-9 和 0 选择语言，BackSpace 返回"),
		SNORKELER_TEXT_ROW(LanguageFollowingDevice, "Using your device’s language until you pick one", "Langue de l’appareil tant que vous n’en choisissez pas", "Se usa el idioma del dispositivo hasta que elijas uno", "Die Gerätesprache gilt, bis du eine wählst", "De taal van je apparaat geldt tot je er een kiest", "Si usa la lingua del dispositivo finché non ne scegli una", "O idioma do aparelho vale até você escolher um", "Sen seçene kadar cihazın dili kullanılır", "選ぶまでは端末の言語を使います", "选择之前使用设备语言"),

		// ---- GRAPHICS page (docs/graphics_settings.md) --------------------------------------------
		SNORKELER_TEXT_ROW(SettingsGraphics, "GRAPHICS", "GRAPHISMES", "GRÁFICOS", "GRAFIK", "GRAFISCH", "GRAFICA", "GRÁFICOS", "GRAFİKLER", "グラフィック", "画面设置"),
		SNORKELER_TEXT_ROW(GraphicsKeys, "Keys: 1-5 preset, 0 / Esc back", "Touches : 1-5 préréglage, 0 / Échap retour", "Teclas: 1-5 ajuste, 0 / Esc volver", "Tasten: 1-5 Stufe, 0 / Esc zurück", "Toetsen: 1-5 niveau, 0 / Esc terug", "Tasti: 1-5 livello, 0 / Esc indietro", "Teclas: 1-5 nível, 0 / Esc voltar", "Tuşlar: 1-5 hazır ayar, 0 / Esc geri", "キー: 1-5 プリセット、0 / Esc 戻る", "按键：1-5 预设，0 / Esc 返回"),
		SNORKELER_TEXT_ROW(GraphicsPresetHeading, "PRESET", "PRÉRÉGLAGE", "PREAJUSTE", "QUALITÄT", "KWALITEIT", "QUALITÀ", "QUALIDADE", "HAZIR AYAR", "プリセット", "画质预设"),
		SNORKELER_TEXT_ROW(GraphicsPresetAuto, "AUTO", "AUTO", "AUTO", "AUTO", "AUTO", "AUTO", "AUTO", "OTOMATİK", "自動", "自动"),
		SNORKELER_TEXT_ROW(GraphicsPresetLow, "LOW", "BAS", "BAJO", "NIEDRIG", "LAAG", "BASSO", "BAIXO", "DÜŞÜK", "低", "低"),
		SNORKELER_TEXT_ROW(GraphicsPresetMedium, "MEDIUM", "MOYEN", "MEDIO", "MITTEL", "GEMIDDELD", "MEDIO", "MÉDIO", "ORTA", "中", "中"),
		SNORKELER_TEXT_ROW(GraphicsPresetHigh, "HIGH", "ÉLEVÉ", "ALTO", "HOCH", "HOOG", "ALTO", "ALTO", "YÜKSEK", "高", "高"),
		SNORKELER_TEXT_ROW(GraphicsPresetUltra, "ULTRA", "ULTRA", "ULTRA", "ULTRA", "ULTRA", "ULTRA", "ULTRA", "ULTRA", "ウルトラ", "极高"),
		SNORKELER_TEXT_ROW(GraphicsPresetCustom, "CUSTOM", "PERSONNALISÉ", "PERSONALIZADO", "BENUTZERDEF.", "AANGEPAST", "PERSONALIZZ.", "PERSONALIZ.", "ÖZEL", "カスタム", "自定义"),
		SNORKELER_TEXT_ROW(GraphicsAutoPcDetail, "Auto-detect", "Détection auto", "Detección auto", "Automatisch", "Automatisch", "Rilevamento auto", "Detecção auto", "Otomatik algıla", "自動検出", "自动检测"),
		SNORKELER_TEXT_ROW(GraphicsAutoPhoneDetail, "Device default", "Défaut de l’appareil", "Predeterminado", "Gerätestandard", "Standaard voor apparaat", "Predefinito dispositivo", "Padrão do aparelho", "Cihaz varsayılanı", "端末の標準設定", "设备默认"),
		SNORKELER_TEXT_ROW(GraphicsRenderScale, "RENDER SCALE", "ÉCHELLE DE RENDU", "ESCALA DE RENDER", "RENDERSKALIERUNG", "RENDERSCHAAL", "SCALA DI RENDER", "ESCALA DE RENDER", "İŞLEME ÖLÇEĞİ", "レンダースケール", "渲染比例"),
		SNORKELER_TEXT_ROW(GraphicsFrameRate, "FRAME RATE", "IMAGES / SEC.", "IMÁGENES / S", "BILDRATE", "FRAMERATE", "FREQUENZA FPS", "TAXA DE QUADROS", "KARE HIZI", "フレームレート", "帧率上限"),
		SNORKELER_TEXT_ROW(GraphicsFrameRateDisplay, "Display", "Écran", "Pantalla", "Bildschirm", "Scherm", "Schermo", "Tela", "Ekran", "ディスプレイ", "跟随屏幕"),
		SNORKELER_TEXT_ROW(GraphicsFrameRateMax, "Max", "Max", "Máx.", "Max", "Max", "Max", "Máx.", "Maks", "最大", "最高"),
		SNORKELER_TEXT_ROW(GraphicsShadows, "SHADOWS", "OMBRES", "SOMBRAS", "SCHATTEN", "SCHADUWEN", "OMBRE", "SOMBRAS", "GÖLGELER", "影", "阴影"),
		SNORKELER_TEXT_ROW(GraphicsWater, "WATER", "EAU", "AGUA", "WASSER", "WATER", "ACQUA", "ÁGUA", "SU", "水面", "水面效果"),
		SNORKELER_TEXT_ROW(GraphicsPlayerDetail, "PLAYER DETAIL", "DÉTAIL JOUEURS", "DETALLE JUGADOR", "SPIELERDETAILS", "SPELERDETAIL", "DETTAGLIO ATLETI", "DETALHE JOGADOR", "OYUNCU DETAYI", "選手ディテール", "球员细节"),
		SNORKELER_TEXT_ROW(GraphicsScenery, "SCENERY", "DÉCOR", "ESCENARIO", "UMGEBUNG", "OMGEVING", "SCENARIO", "CENÁRIO", "ÇEVRE", "背景", "场景装饰"),
		SNORKELER_TEXT_ROW(GraphicsLumen, "LUMEN", "LUMEN", "LUMEN", "LUMEN", "LUMEN", "LUMEN", "LUMEN", "LUMEN", "Lumen", "Lumen"),
		SNORKELER_TEXT_ROW(GraphicsAntiAliasing, "ANTI-ALIASING", "ANTICRÉNELAGE", "ANTIALIASING", "KANTENGLÄTTUNG", "ANTIALIASING", "ANTIALIASING", "ANTIALIASING", "KENAR YUMUŞATMA", "アンチエイリアス", "抗锯齿"),
		SNORKELER_TEXT_ROW(GraphicsVSync, "VSYNC", "VSYNC", "VSYNC", "VSYNC", "VSYNC", "VSYNC", "VSYNC", "DİKEY EŞİTLEME", "垂直同期", "垂直同步"),
		SNORKELER_TEXT_ROW(GraphicsWindowMode, "WINDOW MODE", "MODE FENÊTRE", "MODO VENTANA", "FENSTERMODUS", "VENSTERMODUS", "MODALITÀ FINESTRA", "MODO DE JANELA", "PENCERE MODU", "画面モード", "窗口模式"),
		SNORKELER_TEXT_ROW(GraphicsResolution, "RESOLUTION", "RÉSOLUTION", "RESOLUCIÓN", "AUFLÖSUNG", "RESOLUTIE", "RISOLUZIONE", "RESOLUÇÃO", "ÇÖZÜNÜRLÜK", "解像度", "分辨率"),
		SNORKELER_TEXT_ROW(GraphicsOff, "Off", "Désactivé", "No", "Aus", "Uit", "No", "Desligado", "Kapalı", "オフ", "关"),
		SNORKELER_TEXT_ROW(GraphicsOn, "On", "Activé", "Sí", "Ein", "Aan", "Sì", "Ligado", "Açık", "オン", "开"),
		SNORKELER_TEXT_ROW(GraphicsSimple, "Simple", "Simple", "Simple", "Einfach", "Eenvoudig", "Semplice", "Simples", "Basit", "シンプル", "简洁"),
		SNORKELER_TEXT_ROW(GraphicsFull, "Full", "Complet", "Completo", "Voll", "Volledig", "Completo", "Completo", "Tam", "フル", "完整"),
		SNORKELER_TEXT_ROW(GraphicsMinimal, "Minimal", "Minimal", "Mínimo", "Minimal", "Minimaal", "Minimo", "Mínimo", "En az", "最小", "精简"),
		SNORKELER_TEXT_ROW(GraphicsValLow, "Low", "Bas", "Bajo", "Niedrig", "Laag", "Basso", "Baixo", "Düşük", "低", "低"),
		SNORKELER_TEXT_ROW(GraphicsValMedium, "Medium", "Moyen", "Medio", "Mittel", "Gemiddeld", "Medio", "Médio", "Orta", "中", "中"),
		SNORKELER_TEXT_ROW(GraphicsValHigh, "High", "Élevé", "Alto", "Hoch", "Hoog", "Alto", "Alto", "Yüksek", "高", "高"),
		SNORKELER_TEXT_ROW(GraphicsValUltra, "Ultra", "Ultra", "Ultra", "Ultra", "Ultra", "Ultra", "Ultra", "Ultra", "ウルトラ", "极高"),
		SNORKELER_TEXT_ROW(GraphicsWindowFullscreen, "Fullscreen", "Plein écran", "Pantalla completa", "Vollbild", "Volledig scherm", "Schermo intero", "Tela cheia", "Tam ekran", "フルスクリーン", "全屏"),
		SNORKELER_TEXT_ROW(GraphicsWindowBorderless, "Borderless", "Sans bordure", "Sin bordes", "Randlos", "Randloos", "Senza bordi", "Sem bordas", "Çerçevesiz", "ボーダーレス", "无边框"),
		SNORKELER_TEXT_ROW(GraphicsWindowed, "Windowed", "Fenêtré", "Ventana", "Fenster", "Venster", "Finestra", "Janela", "Pencere", "ウィンドウ", "窗口化"),
		SNORKELER_TEXT_ROW(GraphicsKeepResolution, "KEEP RESOLUTION", "CONSERVER", "MANTENER", "BEHALTEN", "BEHOUDEN", "MANTIENI", "MANTER", "KORU", "解像度を維持", "保留分辨率"),
		SNORKELER_TEXT_ROW(GraphicsRevertResolution, "REVERT ({0}s)", "ANNULER ({0} s)", "REVERTIR ({0} s)", "ZURÜCK ({0} s)", "HERSTELLEN ({0} s)", "RIPRISTINA ({0} s)", "REVERTER ({0} s)", "GERİ AL ({0} sn)", "元に戻す ({0}秒)", "恢复 ({0}秒)"),
		SNORKELER_TEXT_ROW(GraphicsAutoPickedDetail, "Auto: {0}", "Auto : {0}", "Auto: {0}", "Auto: {0}", "Auto: {0}", "Auto: {0}", "Auto: {0}", "Oto: {0}", "自動: {0}", "自动: {0}"),
		SNORKELER_TEXT_ROW(GraphicsAutoEditorDetail, "Editor default", "Défaut éditeur", "Por defecto", "Editor-Standard", "Editor-standaard", "Predefinito editor", "Padrão do editor", "Düzenleyici varsayılanı", "エディター既定", "编辑器默认"),
		SNORKELER_TEXT_ROW(GraphicsRerunBenchmark, "RERUN BENCHMARK", "RELANCER LE TEST", "REPETIR PRUEBA", "BENCHMARK NEU STARTEN", "BENCHMARK OPNIEUW", "RIPETI BENCHMARK", "REPETIR BENCHMARK", "TESTİ YENİDEN ÇALIŞTIR", "ベンチマークを再実行", "重新运行基准测试"),
		SNORKELER_TEXT_ROW(GraphicsBenchmarkMeasuring, "Measuring...", "Mesure en cours...", "Midiendo...", "Messung läuft...", "Bezig met meten...", "Misurazione...", "Medindo...", "Ölçülüyor...", "計測中...", "正在测试..."),
		SNORKELER_TEXT_ROW(GraphicsBenchmarkFailed, "Fallback: High", "Secours : Élevé", "Respaldo: Alto", "Ausweichwert: Hoch", "Terugval: Hoog", "Ripiego: Alto", "Alternativa: Alto", "Yedek: Yüksek", "既定: 高", "默认回退: 高"),

		// ---- REPLAYS page & playback (docs/replays.md) --------------------------------------------
		SNORKELER_TEXT_ROW(CoachReplays, "REPLAYS", "REDIFFUSIONS", "REPETICIONES", "WIEDERHOLUNGEN", "HERHALINGEN", "REPLAY", "REPLAYS", "TEKRARLAR", "リプレイ", "回放"),
		SNORKELER_TEXT_ROW(ReplaysPageTitle, "REPLAYS", "REDIFFUSIONS", "REPETICIONES", "WIEDERHOLUNGEN", "HERHALINGEN", "REPLAY", "REPLAYS", "TEKRARLAR", "リプレイ", "回放"),
		SNORKELER_TEXT_ROW(ReplaysPageNote, "Recorded matches and sim runs. Select one to watch.", "Matchs enregistrés et simulations. Choisissez pour regarder.", "Partidos grabados y simulaciones. Elige uno para ver.", "Aufgezeichnete Spiele und Simulationen. Zum Ansehen wählen.", "Opgenomen wedstrijden en simulaties. Kies om te kijken.", "Partite registrate e simulazioni. Scegli per guardare.", "Partidas gravadas e simulações. Escolha para assistir.", "Kayıtlı maçlar ve simülasyonlar. İzlemek için seç.", "録画された試合とシミュレーション。選んで再生します。", "已录制的比赛与模拟。选择一项观看。"),
		SNORKELER_TEXT_ROW(ReplaysNone, "No saved replays yet. Play a match to record one.", "Aucune rediffusion. Jouez un match pour enregistrer.", "Aún no hay repeticiones. Juega un partido para grabar.", "Noch keine Wiederholungen. Spiele ein Match zum Aufzeichnen.", "Nog geen herhalingen. Speel een wedstrijd om op te nemen.", "Nessun replay salvato. Gioca una partita per registrarlo.", "Nenhum replay salvo. Jogue uma partida para gravar.", "Henüz kayıtlı tekrar yok. Kaydetmek için bir maç oyna.", "保存されたリプレイはまだありません。試合をプレイして録画しましょう。", "暂无已保存的回放。进行一场比赛即可自动录制。"),
		SNORKELER_TEXT_ROW(ReplaysWatch, "WATCH REPLAY", "VOIR LE REPLAY", "VER REPETICIÓN", "WIEDERHOLUNG ANSEHEN", "HERHALING KIJKEN", "GUARDA REPLAY", "VER REPLAY", "TEKRARI İZLE", "リプレイを見る", "观看回放"),
		SNORKELER_TEXT_ROW(ReplaysDelete, "DELETE", "SUPPRIMER", "BORRAR", "LÖSCHEN", "WISSEN", "ELIMINA", "EXCLUIR", "SİL", "削除", "删除"),
		SNORKELER_TEXT_ROW(ReplaysDeleteConfirm, "CONFIRM?", "CONFIRMER ?", "¿CONFIRMAR?", "BESTÄTIGEN?", "BEVESTIG?", "CONFERMA?", "CONFIRMAR?", "ONAYLA?", "本当に削除?", "确认删除?"),
		SNORKELER_TEXT_ROW(ReplaysLoadFailed, "Could not open replay: {0}", "Impossible d'ouvrir : {0}", "No se pudo abrir: {0}", "Wiederholung nicht lesbar: {0}", "Kan herhaling niet openen: {0}", "Impossibile aprire: {0}", "Não foi possível abrir: {0}", "Tekrar açılamadı: {0}", "リプレイを開けません: {0}", "无法打开回放：{0}"),
		SNORKELER_TEXT_ROW(ReplaysInvalidFile, "Invalid replay file", "Fichier de replay invalide", "Archivo de repetición inválido", "Ungültige Wiederholungsdatei", "Ongeldig herhalingsbestand", "File replay non valido", "Arquivo de replay inválido", "Geçersiz tekrar dosyası", "無効なリプレイファイル", "无效的回放文件"),
		SNORKELER_TEXT_ROW(ReplaysTruncated, "CUT", "COUPÉ", "RECORTADO", "GEKÜRZT", "INGEKORT", "TAGLIATO", "CORTADO", "KESİLDİ", "一部省略", "已截断"),
		SNORKELER_TEXT_ROW(ReplaysLastMatch, "LAST MATCH", "DERNIER MATCH", "ÚLTIMO PARTIDO", "LETZTES SPIEL", "LAATSTE WEDSTRIJD", "ULTIMA PARTITA", "ÚLTIMA PARTIDA", "SON MAÇ", "直前の試合", "上一场比赛"),
		SNORKELER_TEXT_ROW(HudReplayKeyHints, "P play/pause · N step · R restart · X speed · C camera · G event · Esc menu", "P lecture/pause · N pas · R début · X vitesse · C caméra · G action · Esc menu", "P reproducir/pausa · N paso · R inicio · X velocidad · C cámara · G evento · Esc menú", "P Start/Pause · N Schritt · R Anfang · X Tempo · C Kamera · G Ereignis · Esc Menü", "P afspelen/pauze · N stap · R opnieuw · X snelheid · C camera · G moment · Esc menu", "P play/pausa · N passo · R inizio · X velocità · C camera · G evento · Esc menu", "P play/pausa · N passo · R início · X velocidade · C câmera · G lance · Esc menu", "P oynat/duraklat · N adım · R başa · X hız · C kamera · G olay · Esc menü", "P 再生/一時停止 · N コマ送り · R 最初から · X 速度 · C カメラ · G イベント · Esc メニュー", "P 播放/暂停 · N 单步 · R 重播 · X 速度 · C 镜头 · G 事件 · Esc 菜单"),
		SNORKELER_TEXT_ROW(HudReplayNextEvent, "EVENT", "ACTION", "EVENTO", "EREIGNIS", "MOMENT", "EVENTO", "LANCE", "OLAY", "イベント", "事件"),

		// ---- PLAYER page --------------------------------------------------------------------------
		SNORKELER_TEXT_ROW(PlayerKeys, "Keys: 1 body, 2 stick hand, 3 next position, 0 back", "Touches : 1 corps, 2 main de la crosse, 3 poste suivant, 0 retour", "Teclas: 1 cuerpo, 2 mano del stick, 3 siguiente posición, 0 volver", "Tasten: 1 Körper, 2 Schlägerhand, 3 nächste Position, 0 zurück", "Toetsen: 1 lichaam, 2 stickhand, 3 volgende positie, 0 terug", "Tasti: 1 corpo, 2 mano della stecca, 3 ruolo successivo, 0 indietro", "Teclas: 1 corpo, 2 mão do taco, 3 próxima posição, 0 voltar", "Tuşlar: 1 beden, 2 sopa eli, 3 sonraki mevki, 0 geri", "キー: 1 体型、2 利き手、3 次のポジション、0 戻る", "按键：1 体型，2 持杆手，3 下一个位置，0 返回"),
		SNORKELER_TEXT_ROW(PlayerBody, "BODY", "CORPS", "CUERPO", "KÖRPER", "LICHAAM", "CORPO", "CORPO", "BEDEN", "体型", "体型"),
		SNORKELER_TEXT_ROW(PlayerStickHand, "STICK HAND", "MAIN DE LA CROSSE", "MANO DEL STICK", "SCHLÄGERHAND", "STICKHAND", "MANO DELLA STECCA", "MÃO DO TACO", "SOPA ELİ", "スティックを持つ手", "持杆手"),
		SNORKELER_TEXT_ROW(BodyMale, "MALE", "HOMME", "HOMBRE", "MANN", "MAN", "UOMO", "HOMEM", "ERKEK", "男性", "男"),
		SNORKELER_TEXT_ROW(BodyFemale, "FEMALE", "FEMME", "MUJER", "FRAU", "VROUW", "DONNA", "MULHER", "KADIN", "女性", "女"),
		SNORKELER_TEXT_ROW(BodyMaleShort, "Male", "Homme", "Hombre", "Mann", "Man", "Uomo", "Homem", "Erkek", "男性", "男"),
		SNORKELER_TEXT_ROW(BodyFemaleShort, "Female", "Femme", "Mujer", "Frau", "Vrouw", "Donna", "Mulher", "Kadın", "女性", "女"),
		SNORKELER_TEXT_ROW(BodyMaleDetail, "Jammers", "Jammer", "Jammer", "Jammer", "Jammer", "Jammer", "Bermuda de natação", "Jammer mayo", "ジャマー", "及膝泳裤"),
		SNORKELER_TEXT_ROW(BodyFemaleDetail, "One-piece suit", "Maillot une pièce", "Bañador de una pieza", "Badeanzug", "Badpak", "Costume intero", "Maiô", "Tek parça mayo", "ワンピース水着", "连体泳衣"),
		SNORKELER_TEXT_ROW(HandRight, "RIGHT-HANDED", "DROITIER", "DIESTRO", "RECHTSHÄNDER", "RECHTSHANDIG", "DESTRORSO", "DESTRO", "SAĞ EL", "右利き", "右手"),
		SNORKELER_TEXT_ROW(HandLeft, "LEFT-HANDED", "GAUCHER", "ZURDO", "LINKSHÄNDER", "LINKSHANDIG", "MANCINO", "CANHOTO", "SOL EL", "左利き", "左手"),
		SNORKELER_TEXT_ROW(HandRightShort, "right-handed", "droitier", "diestro", "Rechtshänder", "rechtshandig", "destrorso", "destro", "sağ el", "右利き", "右手持杆"),
		SNORKELER_TEXT_ROW(HandLeftShort, "left-handed", "gaucher", "zurdo", "Linkshänder", "linkshandig", "mancino", "canhoto", "sol el", "左利き", "左手持杆"),
		SNORKELER_TEXT_ROW(HandRightDetail, "Stick in the right hand", "Crosse dans la main droite", "Stick en la mano derecha", "Schläger in der rechten Hand", "Stick in de rechterhand", "Stecca nella mano destra", "Taco na mão direita", "Sopa sağ elde", "スティックは右手", "右手持球杆"),
		SNORKELER_TEXT_ROW(HandLeftDetail, "Stick in the left hand", "Crosse dans la main gauche", "Stick en la mano izquierda", "Schläger in der linken Hand", "Stick in de linkerhand", "Stecca nella mano sinistra", "Taco na mão esquerda", "Sopa sol elde", "スティックは左手", "左手持球杆"),
		SNORKELER_TEXT_ROW(PlayerPreferredPosition, "PREFERRED POSITION", "POSTE PRÉFÉRÉ", "POSICIÓN PREFERIDA", "WUNSCHPOSITION", "VOORKEURSPOSITIE", "RUOLO PREFERITO", "POSIÇÃO PREFERIDA", "TERCİH EDİLEN MEVKİ", "希望ポジション", "偏好位置"),
		SNORKELER_TEXT_ROW(PlayerNoTeamInFreeSwim, "No team in free swim", "Pas d’équipe en jeu libre", "Sin equipo en juego libre", "Kein Team im freien Spiel", "Geen team bij vrij spel", "Nessuna squadra nel gioco libero", "Sem time no jogo livre", "Serbest oyunda takım yok", "フリープレーではチームなし", "自由练习中没有队伍"),
		SNORKELER_TEXT_ROW(PlayerTeamPlays, "Your team plays {0}", "Votre équipe joue en {0}", "Tu equipo juega con {0}", "Dein Team spielt {0}", "Je team speelt {0}", "La tua squadra gioca col {0}", "Seu time joga no {0}", "Takımın {0} dizilişiyle oynuyor", "チームのフォーメーションは {0}", "你的球队使用 {0} 阵型"),
		SNORKELER_TEXT_ROW(PlayerPlays, "Plays {0}", "Joue {0}", "Juega de {0}", "Spielt {0}", "Speelt {0}", "Gioca {0}", "Joga de {0}", "{0} oynar", "{0} でプレー", "担任 {0}"),
		SNORKELER_TEXT_ROW(PositionAny, "ANY", "INDIFFÉRENT", "CUALQUIERA", "EGAL", "GEEN VOORKEUR", "QUALSIASI", "QUALQUER", "FARK ETMEZ", "指定なし", "不限"),
		SNORKELER_TEXT_ROW(PositionForward, "FORWARD", "AVANT", "DELANTERO", "STÜRMER", "AANVALLER", "ATTACCANTE", "ATACANTE", "FORVET", "フォワード", "前锋"),
		SNORKELER_TEXT_ROW(PositionWing, "WING", "AILIER", "ALA", "FLÜGEL", "VLEUGEL", "ALA", "ALA", "KANAT", "ウイング", "边锋"),
		SNORKELER_TEXT_ROW(PositionCentre, "CENTRE", "CENTRE", "CENTRO", "MITTE", "MIDDEN", "CENTRO", "CENTRO", "ORTA", "センター", "中场"),
		SNORKELER_TEXT_ROW(PositionBack, "BACK", "ARRIÈRE", "DEFENSA", "VERTEIDIGER", "VERDEDIGER", "DIFENSORE", "DEFESA", "DEFANS", "バック", "后卫"),
		SNORKELER_TEXT_ROW(PositionAnyShort, "any position", "poste indifférent", "cualquier posición", "beliebige Position", "geen voorkeurspositie", "ruolo qualsiasi", "qualquer posição", "mevki fark etmez", "ポジション指定なし", "位置不限"),
		SNORKELER_TEXT_ROW(PositionForwardShort, "forward", "avant", "delantero", "Stürmer", "aanvaller", "attaccante", "atacante", "forvet", "フォワード", "前锋"),
		SNORKELER_TEXT_ROW(PositionWingShort, "wing", "ailier", "ala", "Flügel", "vleugel", "ala", "ala", "kanat", "ウイング", "边锋"),
		SNORKELER_TEXT_ROW(PositionCentreShort, "centre", "centre", "centro", "Mitte", "midden", "centro", "centro", "orta", "センター", "中场"),
		SNORKELER_TEXT_ROW(PositionBackShort, "back", "arrière", "defensa", "Verteidiger", "verdediger", "difensore", "defesa", "defans", "バック", "后卫"),
		SNORKELER_TEXT_ROW(PositionAnyDetail, "First free slot", "Première place libre", "Primer puesto libre", "Erster freier Platz", "Eerste vrije plek", "Primo posto libero", "Primeira vaga livre", "İlk boş yer", "最初の空き枠", "第一个空位"),
		SNORKELER_TEXT_ROW(PositionForwardDetail, "CF, else LF", "CF, sinon LF", "CF, si no LF", "CF, sonst LF", "CF, anders LF", "CF, altrimenti LF", "CF, senão LF", "CF, olmazsa LF", "CF、なければ LF", "CF，否则 LF"),
		SNORKELER_TEXT_ROW(PositionWingDetail, "LW / RW, else LF", "LW / RW, sinon LF", "LW / RW, si no LF", "LW / RW, sonst LF", "LW / RW, anders LF", "LW / RW, altrimenti LF", "LW / RW, senão LF", "LW / RW, olmazsa LF", "LW / RW、なければ LF", "LW / RW，否则 LF"),
		SNORKELER_TEXT_ROW(PositionCentreDetail, "C, else CB / FB / RW", "C, sinon CB / FB / RW", "C, si no CB / FB / RW", "C, sonst CB / FB / RW", "C, anders CB / FB / RW", "C, altrimenti CB / FB / RW", "C, senão CB / FB / RW", "C, olmazsa CB / FB / RW", "C、なければ CB / FB / RW", "C，否则 CB / FB / RW"),
		SNORKELER_TEXT_ROW(PositionBackDetail, "CB, else FB / RB", "CB, sinon FB / RB", "CB, si no FB / RB", "CB, sonst FB / RB", "CB, anders FB / RB", "CB, altrimenti FB / RB", "CB, senão FB / RB", "CB, olmazsa FB / RB", "CB、なければ FB / RB", "CB，否则 FB / RB"),
		SNORKELER_TEXT_ROW(PlayerSkills, "YOUR SKILLS THIS GAME", "VOS APTITUDES POUR CETTE PARTIE", "TUS HABILIDADES EN ESTA PARTIDA", "DEINE WERTE IN DIESEM SPIEL", "JE VAARDIGHEDEN DIT SPEL", "LE TUE ABILITÀ IN QUESTA PARTITA", "SUAS HABILIDADES NESTE JOGO", "BU OYUNDAKİ YETENEKLERİN", "このゲームでの能力", "本场比赛能力"),
		SNORKELER_TEXT_ROW(StatSwim, "SWIM", "NAGE", "NADO", "SCHWIMMEN", "ZWEMMEN", "NUOTO", "NADO", "YÜZME", "泳ぎ", "游速"),
		SNORKELER_TEXT_ROW(StatSprint, "SPRINT", "SPRINT", "SPRINT", "SPRINT", "SPRINT", "SCATTO", "ARRANCADA", "SPRİNT", "ダッシュ", "冲刺"),
		SNORKELER_TEXT_ROW(StatFlick, "FLICK", "FLICK", "FLICK", "FLICK", "FLICK", "FLICK", "FLICK", "FIRLATMA", "フリック", "挑射"),
		SNORKELER_TEXT_ROW(StatBump, "BUMP", "POUSSÉE", "EMPUJE", "STOSS", "DUW", "SPINTA", "EMPURRÃO", "İTME", "プッシュ", "推球"),
		SNORKELER_TEXT_ROW(StatBreathHold, "BREATH HOLD", "APNÉE", "APNEA", "APNOE", "ADEM INHOUDEN", "APNEA", "APNEIA", "NEFES TUTMA", "息止め", "憋气"),
		SNORKELER_TEXT_ROW(StatRecovery, "RECOVERY", "RÉCUPÉRATION", "RECUPERACIÓN", "ERHOLUNG", "HERSTEL", "RECUPERO", "RECUPERAÇÃO", "TOPARLANMA", "回復", "恢复"),

		// ---- camera rig (docs/camera_rig.md) ------------------------------------------------------
		// The belt camera the player operates instead of swimming. "Camera rig" has no everyday equivalent
		// in most of the ten, so the tile names it by what it is (a camera that moves) and the detail says
		// how (on a belt); the readout labels are the broadcast terms each language actually uses.
		SNORKELER_TEXT_ROW(SetupCameraRig, "CAMERA RIG", "CAMÉRA MOBILE", "CÁMARA MÓVIL", "KAMERAWAGEN", "CAMERAWAGEN", "TELECAMERA MOBILE", "CÂMERA MÓVEL", "HAREKETLİ KAMERA", "移動カメラ", "移动摄像机"),
		SNORKELER_TEXT_ROW(HomeCameraRigDetail, "Drive the belt camera and film the bots' match", "Pilotez la caméra sur courroie et filmez le match des bots", "Maneja la cámara de la cinta y graba el partido de los bots", "Steuere die Riemenkamera und filme das Spiel der Bots", "Bestuur de riemcamera en film de wedstrijd van de bots", "Guida la telecamera a cinghia e riprendi la partita dei bot", "Conduza a câmera na correia e filme a partida dos bots", "Kayışlı kamerayı sür ve botların maçını çek", "ベルトカメラを操作してボット同士の試合を撮影", "操控皮带摄像机，拍摄机器人之间的比赛"),
		SNORKELER_TEXT_ROW(HomeCameraRigCaption, "bots only", "bots uniquement", "solo bots", "nur Bots", "alleen bots", "solo bot", "só bots", "yalnızca botlar", "ボットのみ", "仅机器人"),
		SNORKELER_TEXT_ROW(TouchAuto, "AUTO", "AUTO", "AUTO", "AUTO", "AUTO", "AUTO", "AUTO", "OTO", "自動", "自动"),
		SNORKELER_TEXT_ROW(TouchZoom, "ZOOM", "ZOOM", "ZOOM", "ZOOM", "ZOOM", "ZOOM", "ZOOM", "ZUM", "ズーム", "变焦"),
		SNORKELER_TEXT_ROW(HudRigBelt, "BELT", "COURROIE", "CINTA", "RIEMEN", "RIEM", "CINGHIA", "CORREIA", "KAYIŞ", "ベルト", "皮带"),
		SNORKELER_TEXT_ROW(HudRigPan, "PAN", "PANO", "PANEO", "SCHWENK", "PAN", "PAN", "PAN", "PAN", "パン", "水平"),
		SNORKELER_TEXT_ROW(HudRigTilt, "TILT", "INCLINAISON", "INCLINACIÓN", "NEIGUNG", "TILT", "TILT", "TILT", "EĞİM", "ティルト", "俯仰"),
		SNORKELER_TEXT_ROW(HudRigZoom, "ZOOM", "ZOOM", "ZOOM", "ZOOM", "ZOOM", "ZOOM", "ZOOM", "ZUM", "ズーム", "变焦"),
		SNORKELER_TEXT_ROW(HudRigAutoOn, "AUTO TRACKING", "SUIVI AUTO", "SEGUIMIENTO AUTO", "AUTO-VERFOLGUNG", "AUTO-VOLGEN", "INSEGUIMENTO AUTO", "RASTREIO AUTO", "OTOMATİK TAKİP", "自動追尾", "自动跟踪"),
		SNORKELER_TEXT_ROW(HudRigManual, "MANUAL", "MANUEL", "MANUAL", "MANUELL", "HANDMATIG", "MANUALE", "MANUAL", "MANUEL", "手動", "手动"),
		SNORKELER_TEXT_ROW(HudRigKeyHints, "A / D belt   mouse pan and tilt   Q / E or wheel zoom   Space auto", "A / D courroie   souris pano et inclinaison   Q / E ou molette zoom   Espace auto", "A / D cinta   ratón paneo e inclinación   Q / E o rueda zoom   Espacio auto", "A / D Riemen   Maus Schwenk und Neigung   Q / E oder Rad Zoom   Leertaste Auto", "A / D riem   muis pan en tilt   Q / E of wiel zoom   spatie auto", "A / D cinghia   mouse pan e tilt   Q / E o rotella zoom   Spazio auto", "A / D correia   mouse pan e tilt   Q / E ou roda zoom   Espaço auto", "A / D kayış   fare pan ve eğim   Q / E veya tekerlek zum   Boşluk oto", "A / D ベルト   マウス パン・ティルト   Q / E またはホイール ズーム   スペース 自動", "A / D 皮带   鼠标 水平和俯仰   Q / E 或滚轮 变焦   空格 自动"),

		// ---- coach mode (docs/coach_mode.md "In the app") ------------------------------------------------
		SNORKELER_TEXT_ROW(SetupCoach, "COACH", "COACH", "ENTRENADOR", "TRAINER", "COACH", "ALLENATORE", "TREINADOR", "ANTRENÖR", "コーチ", "教练"),
		SNORKELER_TEXT_ROW(HomeCoachDetail, "Watch the bots run a play from the playbook", "Regardez les bots jouer une combinaison du répertoire", "Mira a los bots ejecutar una jugada del libro de jugadas", "Sieh zu, wie die Bots einen Spielzug aus dem Playbook laufen", "Kijk hoe de bots een spelpatroon uit het playbook spelen", "Guarda i bot eseguire uno schema del playbook", "Veja os bots executarem uma jogada do playbook", "Botların oyun kitabından bir taktiği oynamasını izle", "ボットがプレーブックの戦術を実行するのを観る", "观看机器人执行战术手册中的战术"),
		SNORKELER_TEXT_ROW(HomeCoachCaption, "playbook", "répertoire", "jugadas", "Playbook", "playbook", "playbook", "playbook", "oyun kitabı", "プレーブック", "战术手册"),
		SNORKELER_TEXT_ROW(CoachPageTitle, "PLAYBOOK", "RÉPERTOIRE", "JUGADAS", "PLAYBOOK", "PLAYBOOK", "PLAYBOOK", "PLAYBOOK", "OYUN KİTABI", "プレーブック", "战术手册"),
		SNORKELER_TEXT_ROW(CoachPageNote, "Pick a play: the bots run it, you watch from above", "Choisissez une combinaison : les bots la jouent, vous regardez d'en haut", "Elige una jugada: los bots la ejecutan y tú la ves desde arriba", "Wähle einen Spielzug: die Bots spielen ihn, du schaust von oben zu", "Kies een spelpatroon: de bots spelen het, jij kijkt van bovenaf", "Scegli uno schema: i bot lo eseguono, tu guardi dall'alto", "Escolha uma jogada: os bots a executam e você assiste de cima", "Bir taktik seç: botlar oynar, sen yukarıdan izlersin", "戦術を選ぶと、ボットが実行し、上から観戦できます", "选择一个战术：机器人执行，你从上方观看"),
		SNORKELER_TEXT_ROW(CoachNoPlays, "No plays found in the playbook", "Aucune combinaison dans le répertoire", "No hay jugadas en el libro de jugadas", "Keine Spielzüge im Playbook gefunden", "Geen spelpatronen in het playbook gevonden", "Nessuno schema nel playbook", "Nenhuma jogada encontrada no playbook", "Oyun kitabında taktik bulunamadı", "プレーブックに戦術が見つかりません", "战术手册中没有找到战术"),
		SNORKELER_TEXT_ROW(CoachPlayFailed, "This play could not be started", "Impossible de lancer cette combinaison", "No se pudo iniciar esta jugada", "Dieser Spielzug konnte nicht gestartet werden", "Dit spelpatroon kon niet worden gestart", "Impossibile avviare questo schema", "Não foi possível iniciar esta jogada", "Bu taktik başlatılamadı", "この戦術を開始できませんでした", "无法开始此战术"),
		SNORKELER_TEXT_ROW(TouchCoachPlay, "PLAY", "LIRE", "INICIAR", "START", "START", "AVVIA", "INICIAR", "OYNAT", "再生", "播放"),
		SNORKELER_TEXT_ROW(TouchCoachPause, "PAUSE", "PAUSE", "PAUSA", "PAUSE", "PAUZE", "PAUSA", "PAUSA", "DURAKLAT", "一時停止", "暂停"),
		SNORKELER_TEXT_ROW(TouchCoachNext, "NEXT", "SUIVANT", "SIGUIENTE", "WEITER", "VOLGENDE", "AVANTI", "PRÓXIMO", "SONRAKİ", "次へ", "下一步"),
		SNORKELER_TEXT_ROW(TouchCoachReplay, "RESET", "DÉBUT", "INICIO", "ANFANG", "BEGIN", "INIZIO", "INÍCIO", "BAŞA", "最初", "从头"),
		SNORKELER_TEXT_ROW(TouchCoachSpeed, "SPEED", "VITESSE", "VELOCIDAD", "TEMPO", "TEMPO", "VELOCITÀ", "VELOCIDADE", "HIZ", "速度", "速度"),
		SNORKELER_TEXT_ROW(TouchCoachCamTop, "TOP", "DESSUS", "ARRIBA", "OBEN", "BOVEN", "ALTO", "CIMA", "ÜST", "真上", "俯视"),
		SNORKELER_TEXT_ROW(TouchCoachCamFollow, "FOLLOW", "SUIVI", "SEGUIR", "FOLGEN", "VOLGEN", "SEGUI", "SEGUIR", "TAKİP", "追従", "跟随"),
		SNORKELER_TEXT_ROW(HudCoachKeyHints, "P play / pause   N next   R replay   X speed   C camera   WASD pan   wheel zoom", "P lecture / pause   N suivant   R revoir   X vitesse   C caméra   WASD déplacer   molette zoom", "P iniciar / pausa   N siguiente   R repetir   X velocidad   C cámara   WASD mover   rueda zoom", "P Start / Pause   N weiter   R nochmal   X Tempo   C Kamera   WASD verschieben   Rad Zoom", "P start / pauze   N volgende   R opnieuw   X tempo   C camera   WASD verschuiven   wiel zoom", "P avvia / pausa   N avanti   R ripeti   X velocità   C telecamera   WASD sposta   rotella zoom", "P iniciar / pausa   N próximo   R repetir   X velocidade   C câmera   WASD mover   roda zoom", "P oynat / duraklat   N sonraki   R tekrar   X hız   C kamera   WASD kaydır   tekerlek zum", "P 再生 / 一時停止   N 次へ   R もう一度   X 速度   C カメラ   WASD 移動   ホイール ズーム", "P 播放 / 暂停   N 下一步   R 重播   X 速度   C 摄像机   WASD 平移   滚轮 变焦"),

		// ---- scenario editor (docs/coach_mode.md) ----------------------------------------------------
		SNORKELER_TEXT_ROW(CoachNewScenario, "NEW SCENARIO", "NOUVEAU", "NUEVO", "NEUES SZENARIO", "NIEUW", "NUOVO", "NOVO", "YENİ", "新規シナリオ", "新建场景"),
		SNORKELER_TEXT_ROW(CoachEdit, "EDIT", "ÉDITER", "EDITAR", "ÄNDERN", "BEWERK", "MODIFICA", "EDITAR", "DÜZENLE", "編集", "编辑"),
		SNORKELER_TEXT_ROW(CoachOwnBadge, "OWN", "PERSO", "PROPIA", "EIGEN", "EIGEN", "MIO", "PRÓPRIA", "KENDİ", "自作", "自建"),
		SNORKELER_TEXT_ROW(EditorTitle, "SCENARIO EDITOR", "ÉDITEUR", "EDITOR", "SZENARIO-EDITOR", "SCENARIO-EDITOR", "EDITOR", "EDITOR", "SENARYO EDİTÖRÜ", "シナリオ編集", "场景编辑器"),
		SNORKELER_TEXT_ROW(EditorUndo, "UNDO", "ANNULER", "DESHACER", "RÜCKGÄNGIG", "ONGEDAAN", "ANNULLA", "DESFAZER", "GERİ AL", "戻す", "撤销"),
		SNORKELER_TEXT_ROW(EditorAddWhite, "+ WHITE", "+ BLANC", "+ BLANCO", "+ WEISS", "+ WIT", "+ BIANCO", "+ BRANCO", "+ BEYAZ", "+ 白", "+ 白队"),
		SNORKELER_TEXT_ROW(EditorAddBlack, "+ BLACK", "+ NOIR", "+ NEGRO", "+ SCHWARZ", "+ ZWART", "+ NERO", "+ PRETO", "+ SİYAH", "+ 黒", "+ 黑队"),
		SNORKELER_TEXT_ROW(EditorTryIt, "TRY IT", "ESSAYER", "PROBAR", "TESTEN", "TESTEN", "PROVA", "TESTAR", "DENE", "試す", "试运行"),
		SNORKELER_TEXT_ROW(EditorSave, "SAVE", "SAUVER", "GUARDAR", "SPEICHERN", "OPSLAAN", "SALVA", "SALVAR", "KAYDET", "保存", "保存"),
		SNORKELER_TEXT_ROW(EditorExportSpec, "EXPORT", "EXPORTER", "EXPORTAR", "EXPORT", "EXPORTEREN", "ESPORTA", "EXPORTAR", "DIŞA AKTAR", "書き出し", "导出"),
		SNORKELER_TEXT_ROW(EditorRemove, "REMOVE", "RETIRER", "QUITAR", "ENTFERNEN", "WEG", "RIMUOVI", "REMOVER", "KALDIR", "削除", "移除"),
		SNORKELER_TEXT_ROW(EditorDone, "DONE", "FINI", "LISTO", "FERTIG", "KLAAR", "FATTO", "PRONTO", "BİTTİ", "完了", "完成"),
		SNORKELER_TEXT_ROW(EditorBottom, "BOTTOM", "FOND", "FONDO", "GRUND", "BODEM", "FONDO", "FUNDO", "DİP", "底", "池底"),
		SNORKELER_TEXT_ROW(EditorSurface, "SURFACE", "SURFACE", "ARRIBA", "OBEN", "BOVEN", "ALTO", "TOPO", "YÜZEY", "水面", "水面"),
		SNORKELER_TEXT_ROW(EditorHasPuck, "PUCK", "PALET", "PUCK", "PUCK", "PUCK", "DISCO", "PUCK", "PAK", "パック", "球"),
		SNORKELER_TEXT_ROW(EditorAttack, "ATTACK", "ATTAQUE", "ATAQUE", "ANGRIFF", "AANVAL", "ATTACCO", "ATAQUE", "HÜCUM", "攻撃", "进攻"),
		SNORKELER_TEXT_ROW(EditorFormation, "FORM", "FORM", "FORM", "FORM", "FORM", "MODULO", "FORM", "DİZİLİŞ", "陣形", "阵型"),
		SNORKELER_TEXT_ROW(EditorOpponents, "OPP", "ADV", "RIVAL", "GEGNER", "TEGEN", "AVV", "RIVAL", "RAKİP", "相手", "对手"),
		SNORKELER_TEXT_ROW(EditorOppDefault, "DEFAULT", "NORMAL", "NORMAL", "NORMAL", "NORMAAL", "NORMALE", "NORMAL", "NORMAL", "標準", "默认"),
		SNORKELER_TEXT_ROW(EditorOppPassive, "PASSIVE", "PASSIF", "PASIVO", "PASSIV", "PASSIEF", "PASSIVO", "PASSIVO", "PASİF", "受動", "被动"),
		SNORKELER_TEXT_ROW(EditorOppStatic, "STATIC", "FIXE", "FIJO", "STATISCH", "STATISCH", "FISSO", "FIXO", "SABİT", "静止", "静止"),
		SNORKELER_TEXT_ROW(EditorBreath, "BREATH", "SOUFFLE", "AIRE", "ATEM", "ADEM", "FIATO", "FÔLEGO", "NEFES", "息", "呼吸"),
		SNORKELER_TEXT_ROW(EditorBreathReal, "REAL", "RÉEL", "REAL", "ECHT", "ECHT", "REALE", "REAL", "GERÇEK", "実戦", "真实"),
		SNORKELER_TEXT_ROW(EditorBreathGenerous, "GENEROUS", "LONG", "LARGO", "LANG", "RUIM", "LUNGO", "LONGO", "UZUN", "長め", "充裕"),
		SNORKELER_TEXT_ROW(EditorBreathOff, "OFF", "SANS", "NO", "AUS", "UIT", "NO", "NÃO", "KAPALI", "なし", "关闭"),
		SNORKELER_TEXT_ROW(EditorRefs, "REFS", "ARB", "ÁRB", "SCHIRI", "SCHEIDS", "ARB", "ÁRB", "HAKEM", "審判", "裁判"),
		SNORKELER_TEXT_ROW(EditorLength, "LEN", "DURÉE", "DUR", "DAUER", "DUUR", "DUR", "DUR", "SÜRE", "時間", "时长"),
		SNORKELER_TEXT_ROW(EditorPos, "POS", "POS", "POS", "POS", "POS", "POS", "POS", "POS", "位置", "位置"),
		SNORKELER_TEXT_ROW(EditorJob, "JOB", "RÔLE", "ROL", "AUFGABE", "TAAK", "RUOLO", "PAPEL", "GÖREV", "役割", "任务"),
		SNORKELER_TEXT_ROW(EditorJobNormal, "NORMAL", "NORMAL", "NORMAL", "NORMAL", "NORMAAL", "NORMALE", "NORMAL", "NORMAL", "通常", "正常"),
		SNORKELER_TEXT_ROW(EditorJobHold, "STAY", "RESTER", "FIJO", "HALTEN", "BLIJVEN", "FERMO", "FICAR", "BEKLE", "待機", "停留"),
		SNORKELER_TEXT_ROW(EditorJobGoTo, "GO TO", "ALLER", "IR A", "ZIEL", "GA NAAR", "VAI A", "IR A", "GİT", "移動", "前往"),
		SNORKELER_TEXT_ROW(EditorJobChase, "CHASE", "PUCK", "PUCK", "JAGEN", "JAGEN", "INSEGUI", "PUCK", "KOVALA", "追う", "追球"),
		SNORKELER_TEXT_ROW(EditorJobCarry, "CARRY", "PORTER", "LLEVAR", "TRAGEN", "DRAGEN", "PORTA", "LEVAR", "TAŞI", "運ぶ", "带球"),
		SNORKELER_TEXT_ROW(EditorJobPass, "PASS", "PASSE", "PASE", "PASS", "PASS", "PASSA", "PASSE", "PAS", "パス", "传球"),
		SNORKELER_TEXT_ROW(EditorJobCustom, "CUSTOM", "PERSO", "PROPIO", "EIGEN", "EIGEN", "PERS", "PRÓPRIO", "ÖZEL", "既存", "自定义"),
		SNORKELER_TEXT_ROW(EditorTapPoint, "TAP COURT", "TOUCHER", "TOCA", "ZIEL TIPPEN", "TIK VELD", "TOCCA", "TOQUE", "DOKUN", "地点をタップ", "点击池面"),
		SNORKELER_TEXT_ROW(EditorPassTo, "TO", "À", "A", "AN", "NAAR", "A", "PARA", "ALICI", "相手", "传给"),
		SNORKELER_TEXT_ROW(EditorLaterPhasesKept, "Later phases, rules and checks stay as they are", "Les phases suivantes, règles et contrôles restent inchangés", "Las fases siguientes, reglas y controles se mantienen igual", "Spätere Phasen, Regeln und Prüfungen bleiben unverändert", "Latere fasen, regels en controles blijven ongewijzigd", "Le fasi successive, regole e verifiche restano invariate", "Fases seguintes, regras e checagens permanecem iguais", "Sonraki aşamalar, kurallar ve kontroller aynen kalır", "後半のフェーズ・ルール・検証はそのまま保持されます", "后续阶段、规则和检查保持不变"),
		SNORKELER_TEXT_ROW(EditorUnsavedPrompt, "Unsaved changes. Leave anyway?", "Modifications non enregistrées. Quitter ?", "¿Cambios sin guardar. Salir igualmente?", "Ungespeicherte Änderungen. Trotzdem verlassen?", "Niet-opgeslagen wijzigingen. Toch verlaten?", "Modifiche non salvate. Uscire comunque?", "Alterações não salvas. Sair mesmo assim?", "Kaydedilmemiş değişiklikler var. Çıkılsın mı?", "未保存の変更があります。閉じますか？", "有未保存的更改，仍要离开吗？"),
		SNORKELER_TEXT_ROW(EditorLeaveAnyway, "LEAVE", "QUITTER", "SALIR", "VERLASSEN", "VERLATEN", "ESCI", "SAIR", "ÇIK", "閉じる", "离开"),
		SNORKELER_TEXT_ROW(EditorCancel, "CANCEL", "ANNULER", "CANCELAR", "ABBRUCH", "ANNULEER", "ANNULLA", "CANCELAR", "İPTAL", "キャンセル", "取消"),
		SNORKELER_TEXT_ROW(EditorSaveTitle, "SAVE SCENARIO", "SAUVER SCÉNARIO", "GUARDAR JUGADA", "SZENARIO SPEICHERN", "SCENARIO OPSLAAN", "SALVA SCHEMA", "SALVAR CENÁRIO", "SENARYOYU KAYDET", "シナリオを保存", "保存场景"),
		SNORKELER_TEXT_ROW(EditorSaveCopyTitle, "SAVE COPY", "SAUVER COPIE", "GUARDAR COPIA", "KOPIE SPEICHERN", "KOPIE OPSLAAN", "SALVA COPIA", "SALVAR CÓPIA", "KOPYA KAYDET", "コピーを保存", "保存副本"),
		SNORKELER_TEXT_ROW(EditorSaveNameHint, "Type a name or keep the suggestion", "Tapez un nom ou gardez la suggestion", "Escribe un nombre o deja la sugerencia", "Namen eingeben oder Vorschlag behalten", "Typ een naam of behoud de suggestie", "Scrivi un nome o tieni il suggerimento", "Digite um nome ou mantenha a sugestão", "Bir ad yaz veya öneriyi bırak", "名前を入力するか候補をそのまま使用", "输入名称或保留建议名称"),
		SNORKELER_TEXT_ROW(EditorSavedStatus, "Saved to Saved/Playbook", "Enregistré dans Saved/Playbook", "Guardado en Saved/Playbook", "Gespeichert in Saved/Playbook", "Opgeslagen in Saved/Playbook", "Salvato in Saved/Playbook", "Salvo em Saved/Playbook", "Saved/Playbook içine kaydedildi", "Saved/Playbook に保存しました", "已保存到 Saved/Playbook"),
		SNORKELER_TEXT_ROW(EditorSpecExported, "Exported to {0}", "Exporté vers {0}", "Exportado a {0}", "Exportiert nach {0}", "Geëxporteerd naar {0}", "Esportato in {0}", "Exportado para {0}", "{0} konumuna aktarıldı", "{0} に書き出しました", "已导出到 {0}"),
		SNORKELER_TEXT_ROW(EditorNeedSwimmers, "Add at least 1 swimmer per side", "Ajoutez au moins 1 nageur par équipe", "Añade al menos 1 jugador por equipo", "Mindestens 1 Spieler pro Team nötig", "Voeg minstens 1 zwemmer per team toe", "Aggiungi almeno 1 giocatore per squadra", "Adicione pelo menos 1 jogador por lado", "Her takıma en az 1 yüzücü ekle", "両チームに1人以上配置してください", "每队至少添加1名队员"),
		SNORKELER_TEXT_ROW(EditorEmptyHint, "Tap + WHITE / + BLACK to place swimmers, drag to move", "Touchez + BLANC / + NOIR pour placer, glissez pour déplacer", "Toca + BLANCO / + NEGRO para colocar, arrastra para mover", "+ WEISS / + SCHWARZ tippen, ziehen zum Bewegen", "Tik + WIT / + ZWART om te plaatsen, sleep om te verplaatsen", "Tocca + BIANCO / + NERO per posizionare, trascina per spostare", "Toque + BRANCO / + PRETO para colocar, arraste para mover", "+ BEYAZ / + SİYAH ile ekle, sürükleyerek taşı", "+ 白 / + 黒 で選手を追加、ドラッグで移動", "点击 + 白队 / + 黑队 添加队员，拖动移动"),
		SNORKELER_TEXT_ROW(EditorLoadError, "Could not load play: {0}", "Impossible de charger le jeu : {0}", "No se pudo cargar la jugada: {0}", "Spielzug konnte nicht geladen werden: {0}", "Spel kon niet worden geladen: {0}", "Impossibile caricare lo schema: {0}", "Não foi possível carregar a jogada: {0}", "Oyun yüklenemedi: {0}", "プレイを読み込めません: {0}", "无法加载战术: {0}"),
		SNORKELER_TEXT_ROW(EditorSaveError, "Could not save play: {0}", "Impossible d'enregistrer : {0}", "No se pudo guardar: {0}", "Konnte nicht gespeichert werden: {0}", "Kon niet worden opgeslagen: {0}", "Impossibile salvare: {0}", "Não foi possível salvar: {0}", "Kaydedilemedi: {0}", "保存できませんでした: {0}", "无法保存: {0}"),
		SNORKELER_TEXT_ROW(EditorOwnLimitReached, "Own-play limit reached ({0}). Delete one to save more.", "Limite atteinte ({0}). Supprimez-en un pour enregistrer.", "Límite alcanzado ({0}). Borra una para guardar más.", "Limit erreicht ({0}). Lösche einen Zug zum Speichern.", "Limiet bereikt ({0}). Verwijder er een om op te slaan.", "Limite raggiunto ({0}). Eliminane uno per salvare.", "Limite atingido ({0}). Exclua um para salvar mais.", "Sınıra ulaşıldı ({0}). Kaydetmek için birini sil.", "保存上限（{0}件）に達しました。1件削除してください。", "已达自建上限（{0}）。请先删除一个再保存。"),
		SNORKELER_TEXT_ROW(EditorContinueDraft, "CONTINUE DRAFT", "REPRENDRE", "SEGUIR BORRADOR", "ENTWURF WEITER", "CONCEPT VERDER", "RIPRENDI BOZZA", "CONTINUAR", "TASLAĞA DEVAM", "下書きを再開", "继续草稿"),
		SNORKELER_TEXT_ROW(MenuPagePrev, "PREV", "PRÉC.", "ANT.", "ZURÜCK", "VORIGE", "PREC.", "ANT.", "ÖNCEKİ", "前へ", "上一页"),
		SNORKELER_TEXT_ROW(MenuPageNext, "NEXT", "SUIV.", "SIG.", "WEITER", "VOLGENDE", "SUCC.", "PRÓX.", "SONRAKİ", "次へ", "下一页"),
		SNORKELER_TEXT_ROW(MenuPageOf, "PAGE {0} / {1}", "PAGE {0} / {1}", "PÁG. {0} / {1}", "SEITE {0} / {1}", "PAGINA {0} / {1}", "PAG. {0} / {1}", "PÁG. {0} / {1}", "SAYFA {0} / {1}", "ページ {0} / {1}", "第 {0} / {1} 页"),
	};

	#undef SNORKELER_TEXT_ROW

	constexpr bool SnorkelerTextRowsInOrder()
	{
		for (int32 Index = 0; Index < static_cast<int32>(UE_ARRAY_COUNT(SnorkelerTextRows)); ++Index)
		{
			if (static_cast<int32>(SnorkelerTextRows[Index].Id) != Index) { return false; }
		}
		return true;
	}
	static_assert(static_cast<int32>(UE_ARRAY_COUNT(SnorkelerTextRows)) == static_cast<int32>(ESnorkelerText::Count),
		"SnorkelerTextRows needs exactly one row per ESnorkelerText");
	static_assert(SnorkelerTextRowsInOrder(), "SnorkelerTextRows must list the rows in ESnorkelerText order");

	constexpr const TCHAR* SnorkelerLanguageCodes[] =
	{
		TEXT("en"), TEXT("fr"), TEXT("es"), TEXT("de"), TEXT("nl"), TEXT("it"), TEXT("pt"), TEXT("tr"), TEXT("ja"), TEXT("zh-Hans"),
	};
	static_assert(UE_ARRAY_COUNT(SnorkelerLanguageCodes) == SnorkelerLanguageCount, "one code per ESnorkelerLanguage");

	constexpr const TCHAR* SnorkelerNativeLabels[] =
	{
		TEXT("ENGLISH"), TEXT("FRANÇAIS"), TEXT("ESPAÑOL"), TEXT("DEUTSCH"), TEXT("NEDERLANDS"), TEXT("ITALIANO"),
		TEXT("PORTUGUÊS"), TEXT("TÜRKÇE"), TEXT("日本語"), TEXT("简体中文"),
	};
	static_assert(UE_ARRAY_COUNT(SnorkelerNativeLabels) == SnorkelerLanguageCount, "one native label per ESnorkelerLanguage");

	/** [Of][In]: each language (row) named in each language (column), columns in ESnorkelerLanguage order. */
	constexpr const TCHAR* SnorkelerLanguageNames[SnorkelerLanguageCount][SnorkelerLanguageCount] =
	{
		{ TEXT("English"), TEXT("Anglais"), TEXT("Inglés"), TEXT("Englisch"), TEXT("Engels"), TEXT("Inglese"), TEXT("Inglês"), TEXT("İngilizce"), TEXT("英語"), TEXT("英语") },
		{ TEXT("French"), TEXT("Français"), TEXT("Francés"), TEXT("Französisch"), TEXT("Frans"), TEXT("Francese"), TEXT("Francês"), TEXT("Fransızca"), TEXT("フランス語"), TEXT("法语") },
		{ TEXT("Spanish"), TEXT("Espagnol"), TEXT("Español"), TEXT("Spanisch"), TEXT("Spaans"), TEXT("Spagnolo"), TEXT("Espanhol"), TEXT("İspanyolca"), TEXT("スペイン語"), TEXT("西班牙语") },
		{ TEXT("German"), TEXT("Allemand"), TEXT("Alemán"), TEXT("Deutsch"), TEXT("Duits"), TEXT("Tedesco"), TEXT("Alemão"), TEXT("Almanca"), TEXT("ドイツ語"), TEXT("德语") },
		{ TEXT("Dutch"), TEXT("Néerlandais"), TEXT("Neerlandés"), TEXT("Niederländisch"), TEXT("Nederlands"), TEXT("Olandese"), TEXT("Holandês"), TEXT("Felemenkçe"), TEXT("オランダ語"), TEXT("荷兰语") },
		{ TEXT("Italian"), TEXT("Italien"), TEXT("Italiano"), TEXT("Italienisch"), TEXT("Italiaans"), TEXT("Italiano"), TEXT("Italiano"), TEXT("İtalyanca"), TEXT("イタリア語"), TEXT("意大利语") },
		{ TEXT("Portuguese"), TEXT("Portugais"), TEXT("Portugués"), TEXT("Portugiesisch"), TEXT("Portugees"), TEXT("Portoghese"), TEXT("Português"), TEXT("Portekizce"), TEXT("ポルトガル語"), TEXT("葡萄牙语") },
		{ TEXT("Turkish"), TEXT("Turc"), TEXT("Turco"), TEXT("Türkisch"), TEXT("Turks"), TEXT("Turco"), TEXT("Turco"), TEXT("Türkçe"), TEXT("トルコ語"), TEXT("土耳其语") },
		{ TEXT("Japanese"), TEXT("Japonais"), TEXT("Japonés"), TEXT("Japanisch"), TEXT("Japans"), TEXT("Giapponese"), TEXT("Japonês"), TEXT("Japonca"), TEXT("日本語"), TEXT("日语") },
		{ TEXT("Chinese (Simplified)"), TEXT("Chinois simplifié"), TEXT("Chino simplificado"), TEXT("Chinesisch (vereinfacht)"), TEXT("Chinees (vereenvoudigd)"), TEXT("Cinese semplificato"), TEXT("Chinês simplificado"), TEXT("Basitleştirilmiş Çince"), TEXT("中国語（簡体字）"), TEXT("简体中文") },
	};

	/** The language in use, loaded on first use: strings are looked up every frame, the ini is not. */
	struct FSnorkelerLanguageState
	{
		bool bLoaded = false;
		bool bChosen = false;
		ESnorkelerLanguage Language = ESnorkelerLanguage::English;
	};

	FSnorkelerLanguageState& SnorkelerLanguageState()
	{
		static FSnorkelerLanguageState State;
		return State;
	}

	int32 SnorkelerLanguageColumn(ESnorkelerLanguage Language)
	{
		const int32 Column = static_cast<int32>(Language);
		return (Column >= 0 && Column < SnorkelerLanguageCount) ? Column : 0;
	}
}

// ---------------------------------------------------------------------------
// Setting
// ---------------------------------------------------------------------------
ESnorkelerLanguage USnorkelerLocalization::GetLanguage()
{
	FSnorkelerLanguageState& State = SnorkelerLanguageState();
	if (!State.bLoaded)
	{
		State.bLoaded = true;
		FString Saved;
		ESnorkelerLanguage Parsed = ESnorkelerLanguage::English;
		// An empty value is what FollowDeviceLanguage writes.
		if (GConfig && GConfig->GetString(SnorkelerLocalizationSection, SnorkelerLocalizationKey, Saved, GGameUserSettingsIni)
			&& ParseLanguage(Saved, Parsed))
		{
			State.bChosen = true;
			State.Language = Parsed;
		}
		else
		{
			State.Language = GetDeviceLanguage();
		}
		UE_LOG(LogSnorkeler, Log, TEXT("[Language] %s (%s; device reports '%s')"), GetLanguageCode(State.Language),
			State.bChosen ? TEXT("chosen") : TEXT("following the device"), *FPlatformMisc::GetDefaultLanguage());
	}
	return State.Language;
}

bool USnorkelerLocalization::HasChosenLanguage()
{
	GetLanguage();
	return SnorkelerLanguageState().bChosen;
}

void USnorkelerLocalization::SetLanguage(ESnorkelerLanguage NewLanguage)
{
	if (NewLanguage >= ESnorkelerLanguage::Count) { return; }
	FSnorkelerLanguageState& State = SnorkelerLanguageState();
	State.bLoaded = true;
	State.bChosen = true;
	State.Language = NewLanguage;
	if (GConfig)
	{
		// Same file and the same flush-at-once rule as the venue and the player profile.
		GConfig->SetString(SnorkelerLocalizationSection, SnorkelerLocalizationKey, GetLanguageCode(NewLanguage), GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Language] %s (chosen)"), GetLanguageCode(NewLanguage));
}

void USnorkelerLocalization::FollowDeviceLanguage()
{
	FSnorkelerLanguageState& State = SnorkelerLanguageState();
	State.bLoaded = true;
	State.bChosen = false;
	State.Language = GetDeviceLanguage();
	if (GConfig)
	{
		GConfig->SetString(SnorkelerLocalizationSection, SnorkelerLocalizationKey, TEXT(""), GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Language] %s (following the device)"), GetLanguageCode(State.Language));
}

ESnorkelerLanguage USnorkelerLocalization::GetDeviceLanguage()
{
	// On iOS this is the first entry of the user's preferred languages (CFLocaleCopyPreferredLanguages),
	// e.g. "es-CO" or "zh-Hans-CN"; on Windows the user's UI language.
	ESnorkelerLanguage Detected = ESnorkelerLanguage::English;
	return LanguageFromCultureCode(FPlatformMisc::GetDefaultLanguage(), Detected) ? Detected : ESnorkelerLanguage::English;
}

// ---------------------------------------------------------------------------
// Strings
// ---------------------------------------------------------------------------
const TCHAR* USnorkelerLocalization::Get(ESnorkelerText Id)
{
	return Get(Id, GetLanguage());
}

const TCHAR* USnorkelerLocalization::Get(ESnorkelerText Id, ESnorkelerLanguage InLanguage)
{
	const int32 Row = static_cast<int32>(Id);
	if (Row < 0 || Row >= static_cast<int32>(ESnorkelerText::Count)) { return TEXT(""); }
	return SnorkelerTextRows[Row].Text[SnorkelerLanguageColumn(InLanguage)];
}

FString USnorkelerLocalization::Format(ESnorkelerText Id, const FStringFormatOrderedArguments& Args)
{
	return FString::Format(Get(Id), Args);
}

const TCHAR* USnorkelerLocalization::GetLanguageCode(ESnorkelerLanguage Language)
{
	return SnorkelerLanguageCodes[SnorkelerLanguageColumn(Language)];
}

const TCHAR* USnorkelerLocalization::GetNativeLabel(ESnorkelerLanguage Language)
{
	return SnorkelerNativeLabels[SnorkelerLanguageColumn(Language)];
}

const TCHAR* USnorkelerLocalization::GetLanguageName(ESnorkelerLanguage Of, ESnorkelerLanguage In)
{
	return SnorkelerLanguageNames[SnorkelerLanguageColumn(Of)][SnorkelerLanguageColumn(In)];
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------
bool USnorkelerLocalization::ParseLanguage(const FString& Text, ESnorkelerLanguage& OutLanguage)
{
	const FString Wanted = Text.TrimStartAndEnd();
	if (Wanted.IsEmpty()) { return false; }

	const UEnum* const LanguageEnum = StaticEnum<ESnorkelerLanguage>();
	for (int32 Index = 0; Index < SnorkelerLanguageCount; ++Index)
	{
		const ESnorkelerLanguage Candidate = static_cast<ESnorkelerLanguage>(Index);
		const bool bToken = LanguageEnum && LanguageEnum->GetNameStringByValue(Index).Equals(Wanted, ESearchCase::IgnoreCase);
		if (bToken
			|| Wanted.Equals(GetLanguageCode(Candidate), ESearchCase::IgnoreCase)
			|| Wanted.Equals(GetLanguageName(Candidate, ESnorkelerLanguage::English), ESearchCase::IgnoreCase)
			|| Wanted.Equals(GetLanguageName(Candidate, Candidate), ESearchCase::IgnoreCase)
			|| Wanted.Equals(GetNativeLabel(Candidate), ESearchCase::IgnoreCase))
		{
			OutLanguage = Candidate;
			return true;
		}
	}
	if (Wanted.Equals(TEXT("chinese"), ESearchCase::IgnoreCase))
	{
		OutLanguage = ESnorkelerLanguage::ChineseSimplified;
		return true;
	}
	return LanguageFromCultureCode(Wanted, OutLanguage);
}

bool USnorkelerLocalization::LanguageFromCultureCode(const FString& CultureCode, ESnorkelerLanguage& OutLanguage)
{
	// "es-CO", "pt_BR", "zh-Hant-TW", "en_US.UTF-8": only the primary subtag decides. Every Chinese variant
	// maps to Simplified Chinese, the only Chinese the game has, which a Traditional reader can follow far
	// better than English.
	FString Primary = CultureCode.TrimStartAndEnd();
	int32 Cut = INDEX_NONE;
	for (const TCHAR Separator : { TCHAR('-'), TCHAR('_'), TCHAR('.'), TCHAR('@') })
	{
		if (Primary.FindChar(Separator, Cut)) { Primary.LeftInline(Cut); }
	}
	if (Primary.IsEmpty()) { return false; }

	for (int32 Index = 0; Index < SnorkelerLanguageCount; ++Index)
	{
		FString CodePrimary = SnorkelerLanguageCodes[Index];
		if (CodePrimary.FindChar(TCHAR('-'), Cut)) { CodePrimary.LeftInline(Cut); }
		if (CodePrimary.Equals(Primary, ESearchCase::IgnoreCase))
		{
			OutLanguage = static_cast<ESnorkelerLanguage>(Index);
			return true;
		}
	}
	return false;
}
