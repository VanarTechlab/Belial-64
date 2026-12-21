//go:build gui && windows

package main

// "Instalar Belial 64.exe": ventana para preparar la SD del cartucho (o una carpeta).
// Solo usa la API de Windows (user32, gdi32, comdlg32, shell32, comctl32) a traves de syscall.

import (
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"syscall"
	"unicode/utf16"
	"unsafe"
)

func init() { runtime.LockOSThread() }

var (
	user32   = syscall.NewLazyDLL("user32.dll")
	gdi32    = syscall.NewLazyDLL("gdi32.dll")
	comdlg32 = syscall.NewLazyDLL("comdlg32.dll")
	shell32  = syscall.NewLazyDLL("shell32.dll")
	comctl32 = syscall.NewLazyDLL("comctl32.dll")
	kernel32 = syscall.NewLazyDLL("kernel32.dll")
	ole32    = syscall.NewLazyDLL("ole32.dll")

	pRegisterClassExW  = user32.NewProc("RegisterClassExW")
	pCreateWindowExW   = user32.NewProc("CreateWindowExW")
	pDefWindowProcW    = user32.NewProc("DefWindowProcW")
	pGetMessageW       = user32.NewProc("GetMessageW")
	pTranslateMessage  = user32.NewProc("TranslateMessage")
	pDispatchMessageW  = user32.NewProc("DispatchMessageW")
	pIsDialogMessageW  = user32.NewProc("IsDialogMessageW")
	pPostQuitMessage   = user32.NewProc("PostQuitMessage")
	pPostMessageW      = user32.NewProc("PostMessageW")
	pSendMessageW      = user32.NewProc("SendMessageW")
	pShowWindow        = user32.NewProc("ShowWindow")
	pUpdateWindow      = user32.NewProc("UpdateWindow")
	pDestroyWindow     = user32.NewProc("DestroyWindow")
	pMessageBoxW       = user32.NewProc("MessageBoxW")
	pLoadCursorW       = user32.NewProc("LoadCursorW")
	pLoadIconW         = user32.NewProc("LoadIconW")
	pLoadImageW        = user32.NewProc("LoadImageW")
	pGetClientRect     = user32.NewProc("GetClientRect")
	pFillRect          = user32.NewProc("FillRect")
	pAdjustWindowRect  = user32.NewProc("AdjustWindowRect")
	pSetWindowTextW    = user32.NewProc("SetWindowTextW")
	pGetWindowTextW    = user32.NewProc("GetWindowTextW")
	pGetWindowTextLenW = user32.NewProc("GetWindowTextLengthW")
	pEnableWindow      = user32.NewProc("EnableWindow")
	pInvalidateRect    = user32.NewProc("InvalidateRect")

	pCreateSolidBrush   = gdi32.NewProc("CreateSolidBrush")
	pCreateFontW        = gdi32.NewProc("CreateFontW")
	pCreateCompatibleDC = gdi32.NewProc("CreateCompatibleDC")
	pSelectObject       = gdi32.NewProc("SelectObject")
	pBitBlt             = gdi32.NewProc("BitBlt")
	pDeleteDC           = gdi32.NewProc("DeleteDC")
	pSetTextColor       = gdi32.NewProc("SetTextColor")
	pSetBkColor         = gdi32.NewProc("SetBkColor")
	pSetBkMode          = gdi32.NewProc("SetBkMode")
	pCreatePen          = gdi32.NewProc("CreatePen")
	pRoundRect          = gdi32.NewProc("RoundRect")

	pGetOpenFileNameW     = comdlg32.NewProc("GetOpenFileNameW")
	pSHBrowseForFolderW   = shell32.NewProc("SHBrowseForFolderW")
	pSHGetPathFromIDListW = shell32.NewProc("SHGetPathFromIDListW")
	pShellExecuteW        = shell32.NewProc("ShellExecuteW")
	pInitCommonControlsEx = comctl32.NewProc("InitCommonControlsEx")
	pGetModuleHandleW     = kernel32.NewProc("GetModuleHandleW")
	pGetLogicalDrives     = kernel32.NewProc("GetLogicalDrives")
	pGetDriveTypeW        = kernel32.NewProc("GetDriveTypeW")
	pCoInitialize         = ole32.NewProc("CoInitialize")
	pCoTaskMemFree        = ole32.NewProc("CoTaskMemFree")
)

const (
	wsChild       = 0x40000000
	wsVisible     = 0x10000000
	wsBorder      = 0x00800000
	wsVScroll     = 0x00200000
	wsTabStop     = 0x00010000
	wsCaption     = 0x00C00000
	wsSysMenu     = 0x00080000
	wsMinimizeBox = 0x00020000
	esAutoHScroll = 0x80
	esMultiline   = 0x4
	esAutoVScroll = 0x40
	esReadOnly    = 0x800
	bsAutoCheck   = 0x3

	wmCreate         = 0x0001
	wmDestroy        = 0x0002
	wmClose          = 0x0010
	wmEraseBkgnd     = 0x0014
	wmSetFont        = 0x0030
	wmCommand        = 0x0111
	wmCtlColorEdit   = 0x0133
	wmCtlColorStatic = 0x0138
	wmApp            = 0x8000
	wmAppLog         = wmApp + 1
	wmAppProg        = wmApp + 2
	wmAppFin         = wmApp + 3

	emSetSel     = 0x00B1
	emReplaceSel = 0x00C2
	bmGetCheck   = 0x00F0
	bmSetCheck   = 0x00F1
	pbmSetRange  = 0x0401
	pbmSetPos    = 0x0402

	mbIconError   = 0x10
	mbIconWarning = 0x30
	mbIconInfo    = 0x40
	mbYesNo       = 0x4
	idYes         = 6

	idMpqBtn  = 101
	idDestBtn = 102
	idInstall = 103
	idLite    = 105
	idClasica = 106
	idLang    = 107
	idSram    = 108

	bsAutoRadio = 0x9
	wsGroup     = 0x00020000
	bnClicked   = 0

	wClient = 640
	hClient = 912

	// v1.0: zona de las dos tarjetas (Lite arriba, Clasica abajo)
	cardX   = 20
	cardW   = 600
	cardY1  = 232
	cardH1  = 164 // v1.0.2: +24 para la casilla de SRAM
	cardY2  = cardY1 + cardH1 + 8
	cardH2  = 104
	headerH = 200
)

type wndClassEx struct {
	cbSize        uint32
	style         uint32
	lpfnWndProc   uintptr
	cbClsExtra    int32
	cbWndExtra    int32
	hInstance     uintptr
	hIcon         uintptr
	hCursor       uintptr
	hbrBackground uintptr
	lpszMenuName  *uint16
	lpszClassName *uint16
	hIconSm       uintptr
}

type msgT struct {
	hwnd     uintptr
	message  uint32
	wParam   uintptr
	lParam   uintptr
	time     uint32
	ptX, ptY int32
	lPrivate uint32
}

type rect struct{ left, top, right, bottom int32 }

type openFileName struct {
	lStructSize       uint32
	hwndOwner         uintptr
	hInstance         uintptr
	lpstrFilter       *uint16
	lpstrCustomFilter *uint16
	nMaxCustFilter    uint32
	nFilterIndex      uint32
	lpstrFile         *uint16
	nMaxFile          uint32
	lpstrFileTitle    *uint16
	nMaxFileTitle     uint32
	lpstrInitialDir   *uint16
	lpstrTitle        *uint16
	flags             uint32
	nFileOffset       uint16
	nFileExtension    uint16
	lpstrDefExt       *uint16
	lCustData         uintptr
	lpfnHook          uintptr
	lpTemplateName    *uint16
	pvReserved        uintptr
	dwReserved        uint32
	flagsEx           uint32
}

type browseInfo struct {
	hwndOwner      uintptr
	pidlRoot       uintptr
	pszDisplayName *uint16
	lpszTitle      *uint16
	ulFlags        uint32
	lpfn           uintptr
	lParam         uintptr
	iImage         int32
}

type initCC struct{ size, icc uint32 }

func call(p *syscall.LazyProc, a ...uintptr) uintptr { r, _, _ := p.Call(a...); return r }

func u16(s string) *uint16 {
	p, err := syscall.UTF16PtrFromString(s)
	if err != nil {
		p, _ = syscall.UTF16PtrFromString("?")
	}
	return p
}

// lista de cadenas separadas por NUL y terminada en doble NUL (filtros del dialogo)
func u16multi(parts ...string) *uint16 {
	var b []uint16
	for _, s := range parts {
		b = append(b, utf16.Encode([]rune(s))...)
		b = append(b, 0)
	}
	b = append(b, 0)
	return &b[0]
}

func rgb(r, g, b uint32) uintptr { return uintptr(r | g<<8 | b<<16) }

var (
	hInst                                        uintptr
	gWin, gMpq, gDest, gInst, gProg              uintptr
	gLog, gMpqBtn, gDestBtn, gLegal              uintptr
	gLite, gClasica, gLiteTxt, gClasicaTxt       uintptr
	gSram                                        uintptr // v1.0.2: casilla de guardado SRAM (Lite)
	gLangBtn, gT1, gT2, gT3, gTLegal             uintptr
	gFondoEs, gFondoEn                           uintptr
	gNegro, gEditBr, gLegalBr, gCardOn, gCardOff uintptr
	gPenOn, gPenOff                              uintptr
	gFont, gFontB, gFontS                        uintptr
	gBase                                        string
	gWorking                                     bool
	gMu                                          sync.Mutex
	gQueue                                       []string
	gProgVal                                     int
	gErr                                         error
	gDestFinal                                   string
	gIsLite                                      = true
	gLiteDone                                    bool
	wndProcCB                                    = syscall.NewCallback(wndProc)
)

func setText(h uintptr, s string) { call(pSetWindowTextW, h, uintptr(unsafe.Pointer(u16(s)))) }

func getText(h uintptr) string {
	n := int(call(pGetWindowTextLenW, h))
	buf := make([]uint16, n+2)
	call(pGetWindowTextW, h, uintptr(unsafe.Pointer(&buf[0])), uintptr(n+1))
	return strings.TrimSpace(syscall.UTF16ToString(buf))
}

func msgBox(text, title string, flags uintptr) uintptr {
	return call(pMessageBoxW, gWin, uintptr(unsafe.Pointer(u16(text))), uintptr(unsafe.Pointer(u16(title))), flags)
}

func logAdd(s string) {
	n := call(pGetWindowTextLenW, gLog)
	if n > 60000 {
		setText(gLog, "")
		n = 0
	}
	call(pSendMessageW, gLog, emSetSel, n, n)
	t := strings.ReplaceAll(s, "\n", "\r\n") + "\r\n"
	call(pSendMessageW, gLog, emReplaceSel, 0, uintptr(unsafe.Pointer(u16(t))))
}

func create(class, text string, style uintptr, x, y, w, h int, id int, font uintptr) uintptr {
	c := call(pCreateWindowExW, 0, uintptr(unsafe.Pointer(u16(class))), uintptr(unsafe.Pointer(u16(text))),
		wsChild|wsVisible|style, uintptr(x), uintptr(y), uintptr(w), uintptr(h), gWin, uintptr(id), hInst, 0)
	call(pSendMessageW, c, wmSetFont, font, 1)
	return c
}

func title(t string, y int) uintptr { return create("STATIC", t, 0, 20, y, 600, 20, 0, gFontB) }

func findMpq() string {
	cands := []string{
		filepath.Join(gBase, "DIABDAT.MPQ"),
		filepath.Join(filepath.Dir(gBase), "DIABDAT.MPQ"),
		`C:\GOG Games\Diablo\DIABDAT.MPQ`,
		`C:\Program Files (x86)\GOG Galaxy\Games\Diablo\DIABDAT.MPQ`,
		`C:\Program Files\GOG Galaxy\Games\Diablo\DIABDAT.MPQ`,
		`C:\Diablo\DIABDAT.MPQ`,
	}
	for _, c := range cands {
		if fileExists(c) {
			return c
		}
	}
	return ""
}

func defaultDest() string {
	m := uint32(call(pGetLogicalDrives))
	for i := 3; i < 26; i++ { // desde D:
		if m&(1<<uint(i)) == 0 {
			continue
		}
		root := string(rune('A'+i)) + `:\`
		if call(pGetDriveTypeW, uintptr(unsafe.Pointer(u16(root)))) == 2 { // DRIVE_REMOVABLE
			return root
		}
	}
	return filepath.Join(gBase, "Belial64")
}

func pickMpq() {
	buf := make([]uint16, 1024)
	o := openFileName{}
	o.lStructSize = uint32(unsafe.Sizeof(o))
	o.hwndOwner = gWin
	o.lpstrFilter = u16multi("DIABDAT.MPQ", "DIABDAT.MPQ;diabdat.mpq", tr("Archivos MPQ", "MPQ files"), "*.mpq")
	o.lpstrFile = &buf[0]
	o.nMaxFile = uint32(len(buf))
	o.lpstrTitle = u16(tr("Busca tu DIABDAT.MPQ (de tu Diablo original, por ejemplo el de GOG)",
		"Find your DIABDAT.MPQ (from your original Diablo, e.g. the GOG one)"))
	o.flags = 0x1000 | 0x800 | 0x8 // FILEMUSTEXIST | PATHMUSTEXIST | NOCHANGEDIR
	if call(pGetOpenFileNameW, uintptr(unsafe.Pointer(&o))) != 0 {
		setText(gMpq, syscall.UTF16ToString(buf))
	}
}

func pickDest() {
	name := make([]uint16, 520)
	t := tr("Elige dónde instalar: la tarjeta SD del cartucho (su raíz) o cualquier carpeta",
		"Choose where to install: the cartridge SD card (its root) or any folder")
	if gIsLite {
		t = tr("Elige dónde guardar la ROM belial64_lite.z64 (la SD del cartucho o cualquier carpeta)",
			"Choose where to save the belial64_lite.z64 ROM (the cartridge SD or any folder)")
	}
	b := browseInfo{hwndOwner: gWin, pszDisplayName: &name[0], lpszTitle: u16(t),
		ulFlags: 0x1 | 0x40} // RETURNONLYFSDIRS | NEWDIALOGSTYLE
	id := call(pSHBrowseForFolderW, uintptr(unsafe.Pointer(&b)))
	if id == 0 {
		return
	}
	path := make([]uint16, 1024)
	if call(pSHGetPathFromIDListW, id, uintptr(unsafe.Pointer(&path[0]))) != 0 {
		setText(gDest, syscall.UTF16ToString(path))
	}
	call(pCoTaskMemFree, id)
}

func lock(on bool) {
	en := uintptr(1)
	if on {
		en = 0
	}
	for _, c := range []uintptr{gMpq, gMpqBtn, gDest, gDestBtn, gInst, gLite, gClasica, gLangBtn, gSram} {
		call(pEnableWindow, c, en)
	}
}

// ---------- textos en los dos idiomas ----------

const liteTxtEs = "•  Todo el juego dentro de una sola ROM de 64 MB: no usa la tarjeta SD.\r\n" +
	"•  Para cartuchos de reproducción (placa de 64 MB) o cualquier flashcart.\r\n" +
	"•  Guarda en el cartucho (FlashRAM o SRAM) o en el Controller Pak.\r\n" +
	"•  La ROM se arma en tu PC a partir de tu DIABDAT.MPQ (tarda un poco más).\r\n" +
	"•  Recortada para caber: menos cinemáticas (una sola victoria), el héroe siempre con armadura media, " +
	"un solo gesto al lanzar hechizos, muertes de monstruos más cortas y voces con menos calidad."
const liteTxtEn = "•  The whole game inside a single 64 MB ROM: no SD card needed.\r\n" +
	"•  For reproduction cartridges (64 MB board) or any flashcart.\r\n" +
	"•  Saves on the cartridge (FlashRAM or SRAM) or on the Controller Pak.\r\n" +
	"•  The ROM is built on your PC from your DIABDAT.MPQ (takes a bit longer).\r\n" +
	"•  Trimmed to fit: fewer cinematics (a single victory), the hero always wears medium armor, " +
	"a single spell-casting animation, shorter monster deaths and lower-quality voices."
const clasicaTxtEs = "•  Para EverDrive 64 / ED64 Plus con tarjeta SD.\r\n" +
	"•  La ROM es pequeña y el juego se lee de la carpeta devilutionx de la SD.\r\n" +
	"•  El juego completo: todas las cinemáticas, una victoria por clase, todas las armaduras y animaciones.\r\n" +
	"•  Las partidas se guardan en la SD."
const clasicaTxtEn = "•  For EverDrive 64 / ED64 Plus with an SD card.\r\n" +
	"•  The ROM is small and the game is read from the devilutionx folder on the SD.\r\n" +
	"•  The full game: all cinematics, one victory per class, all armors and animations.\r\n" +
	"•  Games are saved on the SD."

const legalEs = "Belial 64 es GRATUITO y de LIBRE DISTRIBUCIÓN (si pagaste por él, te han estafado). " +
	"Es un proyecto NO OFICIAL hecho por un fan (Vanar), sin afiliación ni respaldo de Blizzard Entertainment ni de Nintendo. " +
	"Diablo es una marca de Blizzard Entertainment; Nintendo 64 es una marca de Nintendo.\r\n" +
	"No incluye archivos de Blizzard: usa TU propio DIABDAT.MPQ y lo que se crea es solo para tu uso personal (no lo compartas). " +
	"Basado en DevilutionX (Sustainable Use License, uso no comercial); usa libdragon, FFmpeg y las herramientas MPQ de DevilutionX (ver la carpeta LICENCIAS)."
const legalEn = "Belial 64 is FREE and FREELY DISTRIBUTED (if you paid for it, you were scammed). " +
	"It is an UNOFFICIAL fan project (Vanar), not affiliated with or endorsed by Blizzard Entertainment or Nintendo. " +
	"Diablo is a trademark of Blizzard Entertainment; Nintendo 64 is a trademark of Nintendo.\r\n" +
	"It does not include any Blizzard files: use YOUR own DIABDAT.MPQ; what it creates is for your personal use only (do not share it). " +
	"Based on DevilutionX (Sustainable Use License, non-commercial use); uses libdragon, FFmpeg and the DevilutionX MPQ tools (see the LICENCIAS folder)."

func applyTexts() {
	setText(gWin, tr("Belial 64 v1.0.2 - Instalador", "Belial 64 v1.0.2 - Installer"))
	setText(gLangBtn, tr("English", "Español"))
	setText(gT1, tr("1.  ¿Qué versión quieres instalar?", "1.  Which version do you want to install?"))
	setText(gLite, tr("Belial 64 Lite  (ROM de 64 MB, sin SD)", "Belial 64 Lite  (64 MB ROM, no SD)"))
	setText(gLiteTxt, tr(liteTxtEs, liteTxtEn))
	setText(gSram, tr("Guardado del cartucho en SRAM (32 KiB) en vez de FlashRAM (solo si tu cartucho no tiene FlashRAM)",
		"Cartridge save in SRAM (32 KiB) instead of FlashRAM (only if your cartridge has no FlashRAM)"))
	setText(gClasica, tr("Belial 64 Clásica  (SD)", "Belial 64 Classic  (SD)"))
	setText(gClasicaTxt, tr(clasicaTxtEs, clasicaTxtEn))
	setText(gT2, tr("2.  Tu DIABDAT.MPQ (de tu copia original de Diablo, por ejemplo la de GOG)",
		"2.  Your DIABDAT.MPQ (from your original copy of Diablo, e.g. the GOG one)"))
	setText(gMpqBtn, tr("Buscar...", "Browse..."))
	if gIsLite {
		setText(gT3, tr("3.  ¿Dónde guardo la ROM? (la SD del cartucho o una carpeta)",
			"3.  Where should the ROM go? (the cartridge SD or a folder)"))
	} else {
		setText(gT3, tr("3.  ¿Dónde lo instalo? (la raíz de la SD del cartucho, o una carpeta)",
			"3.  Where should it go? (the root of the cartridge SD card, or a folder)"))
	}
	setText(gDestBtn, tr("Elegir...", "Choose..."))
	setText(gTLegal, tr("Avisos legales", "Legal notices"))
	setText(gLegal, tr(legalEs, legalEn))
	setText(gInst, tr("INSTALAR", "INSTALL"))
	if !gWorking && !gLiteDone {
		setText(gLog, "")
		welcome()
	}
	call(pInvalidateRect, gWin, 0, 1)
}

func welcome() {
	logAdd(tr("Bienvenido a Belial 64 v1.0.2 (Diablo para Nintendo 64), por Vanar.",
		"Welcome to Belial 64 v1.0.2 (Diablo for Nintendo 64), by Vanar."))
	logAdd(tr("1) Elige la versión.  2) Busca tu DIABDAT.MPQ.  3) Elige la SD o una carpeta.  4) Pulsa INSTALAR.",
		"1) Pick the version.  2) Find your DIABDAT.MPQ.  3) Pick the SD or a folder.  4) Press INSTALL."))
	if gIsLite {
		logAdd(tr("Lite: se crea la ROM belial64_lite.z64 (64 MB) con tus datos. Hace falta 1,5 GB libres en el disco del PC mientras se arma.",
			"Lite: the belial64_lite.z64 ROM (64 MB) is built with your data. It needs 1.5 GB free on the PC disk while it is built."))
	} else {
		logAdd(tr("Clásica: se crean la carpeta devilutionx y la ROM belial64.z64.",
			"Classic: the devilutionx folder and the belial64.z64 ROM are created."))
	}
	logAdd(tr("Necesitas el Expansion Pak en la consola.", "You need the Expansion Pak in the console."))
}

func setVersion(lite bool) {
	gIsLite = lite
	var a, b uintptr = 1, 0
	if !lite {
		a, b = 0, 1
	}
	call(pSendMessageW, gLite, bmSetCheck, a, 0)
	call(pSendMessageW, gClasica, bmSetCheck, b, 0)
	applyTexts()
}

func install() {
	mpq := getText(gMpq)
	dest := getText(gDest)
	if !fileExists(mpq) {
		msgBox(tr("Primero busca tu DIABDAT.MPQ con el botón \"Buscar...\".\n\nBelial 64 no incluye archivos de Blizzard: necesitas el DIABDAT.MPQ de tu copia original de Diablo (por ejemplo la de GOG).",
			"First find your DIABDAT.MPQ with the \"Browse...\" button.\n\nBelial 64 does not include any Blizzard files: you need the DIABDAT.MPQ from your original copy of Diablo (e.g. the GOG one)."),
			tr("Falta DIABDAT.MPQ", "DIABDAT.MPQ missing"), mbIconWarning)
		return
	}
	if strings.EqualFold(filepath.Base(mpq), "spawn.mpq") {
		msgBox(tr("spawn.mpq es la demo de Diablo. Belial 64 necesita el DIABDAT.MPQ del juego completo.",
			"spawn.mpq is the Diablo demo. Belial 64 needs the DIABDAT.MPQ of the full game."),
			tr("MPQ de la demo", "Demo MPQ"), mbIconWarning)
		return
	}
	if dest == "" {
		msgBox(tr("Elige dónde instalar con el botón \"Elegir...\".", "Choose where to install with the \"Choose...\" button."),
			tr("Falta el destino", "Destination missing"), mbIconWarning)
		return
	}
	setText(gLog, "")
	call(pSendMessageW, gProg, pbmSetPos, 1, 0)
	gWorking = true
	gDestFinal = dest
	lock(true)
	o := &Options{Base: gBase, MPQ: mpq, Dest: dest, Cinematicas: true, Lite: gIsLite,
		SRAM: call(pSendMessageW, gSram, bmGetCheck, 0, 0) == 1,
		Log: func(s string) {
			gMu.Lock()
			gQueue = append(gQueue, s)
			gMu.Unlock()
			call(pPostMessageW, gWin, wmAppLog, 0, 0)
		},
		Progress: func(p int) {
			gMu.Lock()
			gProgVal = p
			gMu.Unlock()
			call(pPostMessageW, gWin, wmAppProg, 0, 0)
		}}
	go func() {
		err := Run(o)
		gMu.Lock()
		gErr = err
		if err != nil {
			gQueue = append(gQueue, "", "*** ERROR: "+err.Error())
		}
		gMu.Unlock()
		call(pPostMessageW, gWin, wmAppLog, 0, 0)
		call(pPostMessageW, gWin, wmAppFin, 0, 0)
	}()
}

func drawCard(dc uintptr, y, h int, on bool) {
	br, pen := gCardOff, gPenOff
	if on {
		br, pen = gCardOn, gPenOn
	}
	ob := call(pSelectObject, dc, br)
	op := call(pSelectObject, dc, pen)
	call(pRoundRect, dc, cardX, uintptr(y), cardX+cardW, uintptr(y+h), 12, 12)
	call(pSelectObject, dc, ob)
	call(pSelectObject, dc, op)
}

func wndProc(hw, msg, wp, lp uintptr) uintptr {
	switch msg {
	case wmCreate:
		gWin = hw
		gLangBtn = create("BUTTON", "English", wsTabStop, 522, 8, 108, 26, idLang, gFont)
		gT1 = title("", 206)
		gLite = create("BUTTON", "", bsAutoRadio|wsGroup|wsTabStop, cardX+12, cardY1+6, 560, 22, idLite, gFontB)
		gLiteTxt = create("STATIC", "", 0, cardX+34, cardY1+30, cardW-46, cardH1-34-24, 0, gFontS)
		gSram = create("BUTTON", "", bsAutoCheck|wsTabStop, cardX+34, cardY1+cardH1-26, cardW-46, 20, idSram, gFontS)
		gClasica = create("BUTTON", "", bsAutoRadio, cardX+12, cardY2+6, 560, 22, idClasica, gFontB)
		gClasicaTxt = create("STATIC", "", 0, cardX+34, cardY2+30, cardW-46, cardH2-34, 0, gFontS)
		y := cardY2 + cardH2 + 10
		gT2 = title("", y)
		gMpq = create("EDIT", findMpq(), wsBorder|esAutoHScroll|wsTabStop, 20, y+22, 480, 24, 0, gFont)
		gMpqBtn = create("BUTTON", "", wsTabStop, 510, y+21, 110, 26, idMpqBtn, gFont)
		y += 60
		gT3 = title("", y)
		gDest = create("EDIT", defaultDest(), wsBorder|esAutoHScroll|wsTabStop, 20, y+22, 480, 24, 0, gFont)
		gDestBtn = create("BUTTON", "", wsTabStop, 510, y+21, 110, 26, idDestBtn, gFont)
		y += 60
		gTLegal = title("", y)
		gLegal = create("EDIT", "", wsBorder|esMultiline|esReadOnly, 20, y+22, 600, 98, 0, gFontS)
		y += 128
		gInst = create("BUTTON", "", wsTabStop, 220, y, 200, 38, idInstall, gFontB)
		y += 48
		gProg = create("msctls_progress32", "", 0, 20, y, 600, 16, 0, gFont)
		call(pSendMessageW, gProg, pbmSetRange, 0, 100<<16)
		y += 24
		gLog = create("EDIT", "", wsBorder|wsVScroll|esMultiline|esAutoVScroll|esReadOnly, 20, y, 600, hClient-y-12, 0, gFont)
		setVersion(true)
		return 0
	case wmEraseBkgnd:
		var r rect
		call(pGetClientRect, hw, uintptr(unsafe.Pointer(&r)))
		call(pFillRect, wp, uintptr(unsafe.Pointer(&r)), gNegro)
		f := gFondoEs
		if gLang == "en" {
			f = gFondoEn
		}
		if f != 0 {
			m := call(pCreateCompatibleDC, wp)
			old := call(pSelectObject, m, f)
			call(pBitBlt, wp, 0, 0, 640, headerH, m, 0, 0, 0x00CC0020)
			call(pSelectObject, m, old)
			call(pDeleteDC, m)
		}
		drawCard(wp, cardY1, cardH1, gIsLite)
		drawCard(wp, cardY2, cardH2, !gIsLite)
		return 1
	case wmCtlColorStatic, wmCtlColorEdit:
		c := lp
		if c == gLegal {
			call(pSetTextColor, wp, rgb(235, 205, 150))
			call(pSetBkColor, wp, rgb(40, 14, 10))
			return gLegalBr
		}
		if c == gLog || c == gMpq || c == gDest {
			call(pSetTextColor, wp, rgb(230, 220, 200))
			call(pSetBkColor, wp, rgb(24, 18, 16))
			return gEditBr
		}
		if c == gLite || c == gLiteTxt || c == gSram || c == gClasica || c == gClasicaTxt {
			on := (c == gLite || c == gLiteTxt || c == gSram) == gIsLite
			if on {
				call(pSetTextColor, wp, rgb(235, 205, 150))
				call(pSetBkColor, wp, rgb(40, 26, 20))
				if c == gLiteTxt || c == gSram || c == gClasicaTxt {
					call(pSetTextColor, wp, rgb(230, 220, 200))
				}
				return gCardOn
			}
			call(pSetTextColor, wp, rgb(150, 132, 112))
			call(pSetBkColor, wp, rgb(24, 18, 15))
			return gCardOff
		}
		call(pSetTextColor, wp, rgb(235, 200, 120))
		call(pSetBkColor, wp, rgb(14, 10, 9))
		call(pSetBkMode, wp, 1) // TRANSPARENT
		return gNegro
	case wmCommand:
		if gWorking {
			return 0
		}
		switch wp & 0xFFFF {
		case idMpqBtn:
			pickMpq()
		case idDestBtn:
			pickDest()
		case idInstall:
			install()
		case idLite:
			setVersion(true)
		case idClasica:
			setVersion(false)
		case idLang:
			if gLang == "es" {
				gLang = "en"
			} else {
				gLang = "es"
			}
			applyTexts()
		}
		return 0
	case wmAppLog:
		gMu.Lock()
		q := gQueue
		gQueue = nil
		gMu.Unlock()
		for _, s := range q {
			logAdd(s)
		}
		return 0
	case wmAppProg:
		gMu.Lock()
		p := gProgVal
		gMu.Unlock()
		call(pSendMessageW, gProg, pbmSetPos, uintptr(p), 0)
		return 0
	case wmAppFin:
		gWorking = false
		gLiteDone = true
		lock(false)
		gMu.Lock()
		err := gErr
		gMu.Unlock()
		if err == nil {
			call(pSendMessageW, gProg, pbmSetPos, 100, 0)
			txt := tr("¡Listo! En la carpeta elegida están la carpeta devilutionx y belial64.z64.\n\n"+
				"- devilutionx va en la RAÍZ de la SD del cartucho.\n- belial64.z64 puede ir en cualquier carpeta de la SD.\n\n"+
				"¿Quieres abrir la carpeta ahora?",
				"Done! The chosen folder has the devilutionx folder and belial64.z64.\n\n"+
					"- devilutionx goes in the ROOT of the cartridge SD card.\n- belial64.z64 can go in any folder on the SD.\n\n"+
					"Do you want to open the folder now?")
			if gIsLite {
				txt = tr("¡Listo! En la carpeta elegida está la ROM belial64_lite.z64.\n\n"+
					"Cópiala a tu cartucho. Necesitas el Expansion Pak.\n\n¿Quieres abrir la carpeta ahora?",
					"Done! The chosen folder has the belial64_lite.z64 ROM.\n\n"+
						"Copy it to your cartridge. You need the Expansion Pak.\n\nDo you want to open the folder now?")
			}
			if msgBox(txt, "Belial 64", mbIconInfo|mbYesNo) == idYes {
				call(pShellExecuteW, hw, uintptr(unsafe.Pointer(u16("open"))), uintptr(unsafe.Pointer(u16(gDestFinal))), 0, 0, 1)
			}
		} else {
			call(pSendMessageW, gProg, pbmSetPos, 0, 0)
			msgBox(tr("Algo falló. Lee el mensaje de ERROR en el cuadro de abajo.", "Something failed. Read the ERROR message in the box below."),
				"Belial 64", mbIconError)
		}
		return 0
	case wmClose:
		if gWorking && msgBox(tr("La instalación sigue en marcha. ¿Cerrar de todas formas?", "The installation is still running. Close anyway?"),
			"Belial 64", mbYesNo|mbIconWarning) != idYes {
			return 0
		}
		call(pDestroyWindow, hw)
		return 0
	case wmDestroy:
		call(pPostQuitMessage, 0)
		return 0
	}
	r, _, _ := pDefWindowProcW.Call(hw, msg, wp, lp)
	return r
}

func main() {
	icc := initCC{8, 0x20} // ICC_PROGRESS_CLASS
	call(pInitCommonControlsEx, uintptr(unsafe.Pointer(&icc)))
	call(pCoInitialize, 0)
	exe, _ := os.Executable()
	gBase = filepath.Dir(exe)
	hInst = call(pGetModuleHandleW, 0)
	h := filepath.Join(gBase, "herramientas")
	gFondoEs = call(pLoadImageW, 0, uintptr(unsafe.Pointer(u16(filepath.Join(h, "fondo_es.bmp")))), 0, 0, 0, 0x10)
	gFondoEn = call(pLoadImageW, 0, uintptr(unsafe.Pointer(u16(filepath.Join(h, "fondo_en.bmp")))), 0, 0, 0, 0x10)
	gNegro = call(pCreateSolidBrush, rgb(14, 10, 9))
	gEditBr = call(pCreateSolidBrush, rgb(24, 18, 16))
	gLegalBr = call(pCreateSolidBrush, rgb(40, 14, 10))
	gCardOn = call(pCreateSolidBrush, rgb(40, 26, 20))
	gCardOff = call(pCreateSolidBrush, rgb(24, 18, 15))
	gPenOn = call(pCreatePen, 0, 2, rgb(200, 150, 80))
	gPenOff = call(pCreatePen, 0, 1, rgb(90, 70, 55))
	seg := uintptr(unsafe.Pointer(u16("Segoe UI")))
	gFont = call(pCreateFontW, uintptr(0xFFFFFFF1), 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 5, 0, seg)  // -15
	gFontB = call(pCreateFontW, uintptr(0xFFFFFFF0), 0, 0, 0, 700, 0, 0, 0, 1, 0, 0, 5, 0, seg) // -16
	gFontS = call(pCreateFontW, uintptr(0xFFFFFFF3), 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 5, 0, seg) // -13

	cls := u16("Belial64Instalador")
	wc := wndClassEx{
		lpfnWndProc:   wndProcCB,
		hInstance:     hInst,
		hIcon:         call(pLoadIconW, 0, 32512),
		hCursor:       call(pLoadCursorW, 0, 32512),
		hbrBackground: gNegro,
		lpszClassName: cls,
	}
	wc.cbSize = uint32(unsafe.Sizeof(wc))
	call(pRegisterClassExW, uintptr(unsafe.Pointer(&wc)))
	style := uintptr(wsCaption | wsSysMenu | wsMinimizeBox)
	r := rect{0, 0, wClient, hClient}
	call(pAdjustWindowRect, uintptr(unsafe.Pointer(&r)), style, 0)
	w := call(pCreateWindowExW, 0, uintptr(unsafe.Pointer(cls)), uintptr(unsafe.Pointer(u16("Belial 64 v1.0.2"))),
		style, uintptr(0x80000000), uintptr(0x80000000), uintptr(r.right-r.left), uintptr(r.bottom-r.top), 0, 0, hInst, 0)
	call(pShowWindow, w, 1)
	call(pUpdateWindow, w)
	var m msgT
	for {
		ret := int32(call(pGetMessageW, uintptr(unsafe.Pointer(&m)), 0, 0, 0))
		if ret <= 0 {
			break
		}
		if call(pIsDialogMessageW, w, uintptr(unsafe.Pointer(&m))) == 0 {
			call(pTranslateMessage, uintptr(unsafe.Pointer(&m)))
			call(pDispatchMessageW, uintptr(unsafe.Pointer(&m)))
		}
	}
}
