package main

// Belial 64 Lite (v1.0): arma la ROM de 64 MB a partir del DIABDAT.MPQ del jugador.
// Es la misma receta que se usa en la nube (armar_lite.sh y los pasos de AL/CI), comprobada archivo por archivo:
//   - diabdat: todo lo del MPQ menos las cinematicas .smk, los .cel de niveles y las armaduras ligera/pesada
//     y los gestos de hechizo fm/qm del heroe;
//   - graficos grandes en bloques comprimidos: monstruos y heroe en B64V (un bloque por direccion de la
//     animacion, hasta 16 KiB; FPS12), aldeanos y misiles en B64B de 16 KiB;
//   - las 28 muertes de monstruos con la mitad de fotogramas (se queda el ultimo, el cadaver);
//   - el resto comprimido (mkasset nivel 2); sonidos en ULC 22 kHz sin picos al tope, voces de aldeanos
//     en calidad 20 y musica en mono;
//   - CEL de niveles preparados y las cinematicas (logo, intro, victoria, final, creditos, Carnicero).
// Lo que no sale del MPQ (codigo, imagen de arranque, assets de DevilutionX, traduccion) viene en datos\lite.

import (
	"crypto/md5"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"math"
	"os"
	"path/filepath"
	"runtime"
	"sort"
	"strings"
	"sync"
)

const liteRomMax = 0x03FD0000 // la zona de paso de la SD y la FlashRAM imitada van detras (EverDrive)

// muertes con la mitad de fotogramas: archivo -> fotogramas que usa el juego (0 = todos los del archivo)
var liteDeaths = map[string]int{
	"monsters/snake/snaked.clx": 0, "monsters/goatmace/goatd.clx": 0, "monsters/acid/acidd.clx": 16,
	"monsters/skelsd/sklsrd.clx": 0, "monsters/skelaxe/sklaxd.clx": 0, "monsters/mage/maged.clx": 0,
	"monsters/thin/thind.clx": 0, "monsters/falsword/falld.clx": 0, "monsters/fatc/fatcd.clx": 0,
	"monsters/succ/scbsd.clx": 0, "monsters/magma/magmad.clx": 0, "monsters/rhino/rhinod.clx": 0,
	"monsters/bigfall/fallgd.clx": 0, "monsters/black/blackd.clx": 0, "monsters/sking/skingd.clx": 0,
	"monsters/zombie/zombied.clx": 0, "monsters/sneak/sneakd.clx": 0, "monsters/bat/batd.clx": 0,
	"monsters/tsneak/tsneakd.clx": 0, "monsters/demskel/demskld.clx": 0, "monsters/fat/fatd.clx": 0,
	"monsters/unrav/unravd.clx": 0, "monsters/falspear/phalld.clx": 0, "monsters/mega/megad.clx": 0,
	"monsters/skelbow/sklbwd.clx": 0, "monsters/gargoyle/gargod.clx": 0, "monsters/scav/scavd.clx": 0,
	"monsters/goatbow/goatbd.clx": 0,
}

// cinematicas de la Lite: nombre -> kbps del video
var liteCines = []struct {
	name string
	kbps int
}{{"logo", 250}, {"diablo1", 800}, {"diabvic2", 800}, {"diabend", 800}, {"loopdend", 800}}

type liteFile struct {
	rel  string // ruta dentro de diabdat, en minusculas y con /
	src  string // archivo desempaquetado
	kind int
}

const (
	lkC2 = iota
	lkB64B
	lkDeath
	lkUlc
	lkUlcQ20
	lkUlcMono
)

// liteKeep decide que hace la Lite con cada archivo del MPQ desempaquetado
func liteKeep(rel string) (bool, int) {
	parts := strings.Split(rel, "/")
	ext := filepath.Ext(rel)
	top := parts[0]
	switch {
	case ext == ".smk":
		return false, 0
	case top == "levels" && ext == ".cel":
		return false, 0
	case top == "plrgfx" && ext == ".clx":
		// solo la armadura media (segunda letra de la carpeta = m) y sin los gestos de hechizo fm/qm
		if len(parts) != 4 || len(parts[2]) < 2 || parts[2][1] != 'm' {
			return false, 0
		}
		b := parts[3]
		if len(b) >= 5 && (b[3:5] == "fm" || b[3:5] == "qm") {
			return false, 0
		}
		return true, lkB64B
	case top == "monsters" && ext == ".clx":
		if _, ok := liteDeaths[rel]; ok {
			return true, lkDeath
		}
		return true, lkB64B
	case (top == "towners" || top == "missiles") && ext == ".clx":
		return true, lkB64B
	case ext == ".wav":
		switch {
		case top == "music":
			return true, lkUlcMono
		case top == "sfx" && len(parts) > 1 && parts[1] == "towners":
			return true, lkUlcQ20
		default:
			return true, lkUlc
		}
	}
	return true, lkC2
}

// RunLite arma belial64_lite.z64 en o.Dest
func RunLite(o *Options) error {
	prog := func(p int) {
		if o.Progress != nil {
			o.Progress(p)
		}
	}
	lite := filepath.Join(o.Base, "datos", "lite")
	for _, f := range []string{"codigo.bin", "belial.spl", "es.lix"} {
		if !fileExists(filepath.Join(lite, f)) {
			return errors.New(tr("faltan archivos del instalador (datos\\lite\\"+f+"): descomprime de nuevo el zip completo",
				"installer files are missing (datos\\lite\\"+f+"): extract the whole zip again"))
		}
	}
	if !dirExists(filepath.Join(lite, "assets")) {
		return errors.New(tr("falta datos\\lite\\assets: descomprime de nuevo el zip completo",
			"datos\\lite\\assets is missing: extract the whole zip again"))
	}
	tools := map[string]string{}
	for _, t := range []string{"ffmpeg", "mkasset", "mkdfs", "audioconv64", "n64tool", "ed64romconfig", "unpack_and_minify_mpq"} {
		p := toolPath(o.Base, t)
		if !fileExists(p) {
			return errors.New(tr("falta herramientas\\"+t+exeSuffix+" (descomprime de nuevo el zip completo)",
				"herramientas\\"+t+exeSuffix+" is missing (extract the whole zip again)"))
		}
		tools[t] = p
	}
	if err := os.MkdirAll(o.Dest, 0o755); err != nil {
		return fmt.Errorf(tr("no se puede escribir en %s: %v", "cannot write to %s: %v"), o.Dest, err)
	}
	work, err := os.MkdirTemp(o.Work, "belial64_lite_")
	if err != nil {
		return err
	}
	if !o.KeepWork {
		defer os.RemoveAll(work)
	}
	fs := filepath.Join(work, "fs")

	// 1. MPQ
	o.Log(tr("[1/7] Desempaquetando tu DIABDAT.MPQ (unos minutos)...", "[1/7] Unpacking your DIABDAT.MPQ (a few minutes)..."))
	prog(2)
	diabdat, err := unpackMPQ(o, work)
	if err != nil {
		return err
	}
	if err := checkDiabdat(diabdat); err != nil {
		return err
	}
	prog(20)

	// 2. lista de archivos
	var files []liteFile
	err = filepath.Walk(diabdat, func(p string, info os.FileInfo, err error) error {
		if err != nil || info.IsDir() {
			return err
		}
		rel, _ := filepath.Rel(diabdat, p)
		rel = strings.ToLower(filepath.ToSlash(rel))
		if ok, k := liteKeep(rel); ok {
			files = append(files, liteFile{rel, p, k})
		}
		return nil
	})
	if err != nil {
		return err
	}
	sort.Slice(files, func(i, j int) bool { return files[i].rel < files[j].rel })
	o.logf(tr("    %d archivos del juego", "    %d game files"), len(files))

	// 3. graficos y datos comprimidos
	o.Log(tr("[2/7] Comprimiendo los gráficos (en bloques)...", "[2/7] Compressing the graphics (in blocks)..."))
	if err := liteCompress(o, tools["mkasset"], work, fs, files, func(p int) { prog(20 + p*25/100) }); err != nil {
		return err
	}
	prog(45)

	// 4. sonidos
	o.Log(tr("[3/7] Convirtiendo los sonidos, las voces y la música...", "[3/7] Converting sounds, voices and music..."))
	if err := liteAudio(o, tools["audioconv64"], work, fs, files, func(p int) { prog(45 + p*25/100) }); err != nil {
		return err
	}
	prog(70)

	// 5. assets de DevilutionX y CEL de niveles
	o.Log(tr("[4/7] Preparando los niveles y los archivos de DevilutionX...", "[4/7] Preparing the levels and the DevilutionX files..."))
	if _, err := copyTree(filepath.Join(lite, "assets"), filepath.Join(fs, "assets")); err != nil {
		return err
	}
	n64 := filepath.Join(fs, "n64")
	if err := os.MkdirAll(n64, 0o755); err != nil {
		return err
	}
	if err := convertAllCels(diabdat, n64, func(f string, a ...any) {}); err != nil {
		return err
	}
	os.Remove(filepath.Join(n64, "nlevels_towndata_town.cel.n64")) // la Lite solo usa una copia del pueblo
	if sums, _ := filepath.Glob(filepath.Join(n64, "*.sum")); len(sums) > 0 {
		for _, f := range sums { // las sumas solo sirven a la Clasica (SD)
			os.Remove(f)
		}
	}
	prog(73)

	// 6-8. cinematicas, disco DFS y ROM. Si la ROM pasa del maximo (las herramientas de Windows no comprimen
	// exactamente igual que las de Linux con las que se midio), se vuelven a convertir las cinematicas largas
	// con menos kbps, lo justo para que quepa con un margen.
	cine := filepath.Join(n64, "cine")
	if err := os.MkdirAll(cine, 0o755); err != nil {
		return err
	}
	gendata := findCI(diabdat, "gendata")
	smk := filepath.Join(work, "carnicero.smk")
	hayCarnicero := true
	if err := extractHidden(o.MPQ, 77, smk); err != nil {
		hayCarnicero = false
		o.logf(tr("    AVISO: no se pudo sacar la escena del Carnicero (%v); la misión funciona igual, sin vídeo",
			"    WARNING: could not extract the Butcher's scene (%v); the quest works anyway, without video"), err)
	}
	rom := filepath.Join(o.Dest, "belial64_lite.z64")
	tmpRom := filepath.Join(work, "belial64_lite.z64")
	dfs := filepath.Join(work, "lite.dfs")
	objetivo := map[string]int{} // kbps de cada cinematica en el siguiente intento (vacio = los de siempre)
	var st os.FileInfo
	for intento := 0; ; intento++ {
		o.Log(tr("[5/7] Convirtiendo las cinemáticas (tarda varios minutos)...", "[5/7] Converting the cinematics (takes several minutes)..."))
		for i, c := range liteCines {
			src := findCI(gendata, c.name+".smk")
			if src == "" {
				return fmt.Errorf(tr("falta gendata\\%s.smk en tu MPQ", "gendata\\%s.smk is missing in your MPQ"), c.name)
			}
			if intento > 0 && c.name == "logo" {
				continue // el logo es corto: no se toca
			}
			o.logf(tr("    cinemática %s (%d de %d)", "    cinematic %s (%d of %d)"), c.name, i+1, len(liteCines)+1)
			if err := liteCine(o, tools, src, cine, c.name, cineKbps(objetivo, c.name, c.kbps)); err != nil {
				return err
			}
			prog(73 + (i+1)*3)
		}
		if hayCarnicero {
			o.logf(tr("    escena del Carnicero (%d de %d)", "    the Butcher's scene (%d of %d)"), len(liteCines)+1, len(liteCines)+1)
			if err := liteCine(o, tools, smk, cine, "carnicero", cineKbps(objetivo, "carnicero", 800)); err != nil {
				return err
			}
		}
		prog(92)

		// 7. todo en minusculas (el disco virtual busca en minusculas) y disco DFS
		o.Log(tr("[6/7] Armando el disco de datos...", "[6/7] Building the data disk..."))
		if err := lowerTree(fs); err != nil {
			return err
		}
		if intento == 0 {
			if h, n, err := liteFingerprint(fs); err == nil {
				o.logf(tr("    huella de los datos: %s (%d archivos, sin las cinemáticas)", "    data fingerprint: %s (%d files, without the cinematics)"), h, n)
			}
		}
		os.Remove(dfs)
		if err := runLD(o, tools["mkdfs"], dfs, fs); err != nil {
			return fmt.Errorf("mkdfs: %v", err)
		}
		prog(95)

		// 8. ROM
		o.Log(tr("[7/7] Armando la ROM belial64_lite.z64...", "[7/7] Building the belial64_lite.z64 ROM..."))
		os.Remove(tmpRom)
		if err := runLD(o, tools["n64tool"], "--toc", "--title", "BELIAL 64", "--output", tmpRom,
			"--align", "256", filepath.Join(lite, "codigo.bin"), "--align", "256", dfs,
			"--align", "16", filepath.Join(lite, "belial.spl"), "--align", "16", filepath.Join(lite, "es.lix")); err != nil {
			return fmt.Errorf("n64tool: %v", err)
		}
		// v1.0.2: la cabecera dice a la EverDrive o al emulador que memoria de guardado ofrecer. El juego no depende de
		// ella: al arrancar mira si hay FlashRAM, si no SRAM, y siempre puede usar el Controller Pak.
		saveType := "flashram"
		if o.SRAM {
			saveType = "sram256k"
		}
		o.logf(tr("    guardado en el cartucho: %s", "    cartridge save: %s"), map[bool]string{false: "FlashRAM (128 KiB)", true: "SRAM (32 KiB)"}[o.SRAM])
		if err := runLD(o, tools["ed64romconfig"], "--savetype", saveType, tmpRom); err != nil {
			return fmt.Errorf("ed64romconfig: %v", err)
		}
		var err error
		st, err = os.Stat(tmpRom)
		if err != nil {
			return err
		}
		if st.Size() <= liteRomMax {
			break
		}
		sobra := st.Size() - liteRomMax
		video := cineVideoBytes(cine)
		if intento >= 3 || video <= 0 {
			return fmt.Errorf(tr("la ROM salió demasiado grande (%d bytes, máximo %d): avisa a Vanar",
				"the ROM came out too big (%d bytes, maximum %d): please tell Vanar"), st.Size(), liteRomMax)
		}
		// lo que sobra mas 256 KiB de margen (+10% por si ffmpeg no llega), repartido entre las cinematicas largas.
		// Ojo: ffmpeg casi nunca llega a los kbps pedidos (MEDIDO: la intro sale a ~377 de 800), asi que el
		// objetivo nuevo se calcula sobre los kbps REALES de cada cinematica, no sobre los pedidos.
		quitar := float64(sobra+256*1024) * 1.10
		factor := 1 - quitar/float64(video)
		if factor < 0.5 {
			factor = 0.5
		}
		nombres := []string{"carnicero"}
		for _, c := range liteCines {
			if c.name != "logo" {
				nombres = append(nombres, c.name)
			}
		}
		for _, nm := range nombres {
			if r := m1vKbps(filepath.Join(cine, nm+".m1v")); r > 0 {
				k := int(r*factor + 0.5)
				if k < 150 {
					k = 150
				}
				objetivo[nm] = k
			}
		}
		o.logf(tr("    la ROM pasa del máximo por %d KiB: se vuelven a convertir las cinemáticas largas con un %d%% menos de datos",
			"    the ROM is %d KiB over the maximum: converting the long cinematics again with %d%% less data"),
			(sobra+1023)/1024, int((1-factor)*100+0.5))
	}
	if err := copyFile(tmpRom, rom); err != nil {
		return err
	}
	os.WriteFile(filepath.Join(o.Dest, tr("LEEME_Belial64_Lite.txt", "README_Belial64_Lite.txt")),
		append([]byte{0xEF, 0xBB, 0xBF}, tr(leemeLite, readmeLite)...), 0o644)
	prog(100)
	o.Log("")
	o.logf(tr("LISTO. ROM: %s (%.1f MB, libres %d KiB)", "DONE. ROM: %s (%.1f MB, %d KiB free)"),
		rom, float64(st.Size())/1048576, (liteRomMax-st.Size())/1024)
	o.Log(tr("Cópiala al cartucho (EverDrive, cartucho de reproducción de 64 MB...). Necesitas el Expansion Pak.",
		"Copy it to the cartridge (EverDrive, 64 MB reproduction cart...). You need the Expansion Pak."))
	return nil
}

// runLD ejecuta una herramienta de libdragon. En Windows le pasa las rutas con "/" (Windows las acepta igual):
// mkasset y audioconv64 sacan el nombre del archivo buscando el ultimo "/" y con "\\" fallaban
// ("mkasset: exit status 1": intentaban crear "<salida>/C:\\...\\b003201").
func runLD(o *Options, exe string, args ...string) error {
	if exeSuffix != "" {
		for i, a := range args {
			args[i] = strings.ReplaceAll(a, "\\", "/")
		}
	}
	return runTool(o, exe, args...)
}

// ---------- compresion ----------

// mkassetBatch comprime (nivel 2, ventana 256 KiB) todos los archivos de srcDir a outDir, en tandas
func mkassetBatch(o *Options, mkasset, srcDir, outDir string, names []string) error {
	if err := os.MkdirAll(outDir, 0o755); err != nil {
		return err
	}
	const tanda = 200
	var wg sync.WaitGroup
	errs := make(chan error, len(names)/tanda+2)
	sem := make(chan struct{}, workers())
	for i := 0; i < len(names); i += tanda {
		j := i + tanda
		if j > len(names) {
			j = len(names)
		}
		args := []string{"-c", "2", "-w", "256", "-o", outDir}
		for _, n := range names[i:j] {
			args = append(args, filepath.Join(srcDir, n))
		}
		wg.Add(1)
		sem <- struct{}{}
		go func(a []string) {
			defer wg.Done()
			defer func() { <-sem }()
			if err := runLD(o, mkasset, a...); err != nil {
				errs <- fmt.Errorf("mkasset: %v", err)
			}
		}(args)
	}
	wg.Wait()
	close(errs)
	return <-errs
}

func workers() int {
	n := runtime.NumCPU()
	if n > 8 {
		n = 8
	}
	if n < 1 {
		n = 1
	}
	return n
}

func liteCompress(o *Options, mkasset, work, fs string, files []liteFile, prog func(int)) error {
	in := filepath.Join(work, "c_in")
	out := filepath.Join(work, "c_out")
	os.RemoveAll(in)
	os.RemoveAll(out)
	if err := os.MkdirAll(in, 0o755); err != nil {
		return err
	}
	type plan struct {
		f      liteFile
		raw    int
		blocks []string
		cuts   []int // FPS12: B64V (inicio de cada bloque y el final); nil = B64B de 16 KiB
		whole  string
	}
	var plans []plan
	var names []string
	k := 0
	for _, f := range files {
		if f.kind != lkC2 && f.kind != lkB64B && f.kind != lkDeath {
			continue
		}
		data, err := os.ReadFile(f.src)
		if err != nil {
			return err
		}
		if f.kind == lkDeath {
			data, err = clxHalfFrames(data, liteDeaths[f.rel])
			if err != nil {
				return fmt.Errorf("%s: %v", f.rel, err)
			}
		}
		p := plan{f: f, raw: len(data)}
		if f.kind == lkC2 {
			k++
			n := fmt.Sprintf("w%06d", k)
			if err := os.WriteFile(filepath.Join(in, n), data, 0o644); err != nil {
				return err
			}
			p.whole = n
			names = append(names, n)
		} else if top := strings.SplitN(f.rel, "/", 2)[0]; top == "monsters" || top == "plrgfx" {
			// FPS12: monstruos y heroe en bloques de tamano variable, cortados por direcciones y fotogramas
			p.cuts = clxCuts(data)
			for i := 0; i+1 < len(p.cuts); i++ {
				k++
				n := fmt.Sprintf("b%06d", k)
				if err := os.WriteFile(filepath.Join(in, n), data[p.cuts[i]:p.cuts[i+1]], 0o644); err != nil {
					return err
				}
				p.blocks = append(p.blocks, n)
				names = append(names, n)
			}
		} else {
			for off := 0; off < len(data) || off == 0; off += 16384 {
				e := off + 16384
				if e > len(data) {
					e = len(data)
				}
				k++
				n := fmt.Sprintf("b%06d", k)
				if err := os.WriteFile(filepath.Join(in, n), data[off:e], 0o644); err != nil {
					return err
				}
				p.blocks = append(p.blocks, n)
				names = append(names, n)
				if e == len(data) {
					break
				}
			}
		}
		plans = append(plans, p)
	}
	prog(10)
	if err := mkassetBatch(o, mkasset, in, out, names); err != nil {
		return err
	}
	prog(90)
	for _, p := range plans {
		dst := filepath.Join(fs, "diabdat", filepath.FromSlash(p.f.rel))
		if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
			return err
		}
		if p.whole != "" {
			if err := os.Rename(filepath.Join(out, p.whole), dst); err != nil {
				return err
			}
			continue
		}
		// B64B (big endian): "B64B" raw bsize n offs[n+1] y los bloques (cada uno a tamano par)
		var blocks [][]byte
		for _, n := range p.blocks {
			b, err := os.ReadFile(filepath.Join(out, n))
			if err != nil {
				return err
			}
			blocks = append(blocks, b)
		}
		nb := len(blocks)
		hdr := 16 + 4*(nb+1)
		if p.cuts != nil {
			hdr += 4 * (nb + 1) // B64V: tambien starts[n+1]
		}
		buf := make([]byte, hdr)
		copy(buf, "B64B")
		binary.BigEndian.PutUint32(buf[4:], uint32(p.raw))
		binary.BigEndian.PutUint32(buf[8:], 16384)
		binary.BigEndian.PutUint32(buf[12:], uint32(nb))
		if p.cuts != nil {
			// FPS12, B64V (big endian): "B64V" raw 0 n offs[n+1] starts[n+1] y los bloques
			copy(buf, "B64V")
			binary.BigEndian.PutUint32(buf[8:], 0)
			for i, c := range p.cuts {
				binary.BigEndian.PutUint32(buf[16+4*(nb+1)+4*i:], uint32(c))
			}
		}
		pos := hdr
		for i, b := range blocks {
			binary.BigEndian.PutUint32(buf[16+4*i:], uint32(pos))
			pos += len(b) + len(b)&1
		}
		binary.BigEndian.PutUint32(buf[16+4*nb:], uint32(pos))
		for _, b := range blocks {
			buf = append(buf, b...)
			if len(b)&1 != 0 {
				buf = append(buf, 0)
			}
		}
		if err := os.WriteFile(dst, buf, 0o644); err != nil {
			return err
		}
	}
	os.RemoveAll(in)
	os.RemoveAll(out)
	prog(100)
	return nil
}

// FPS12: cortes de un .clx de monstruo o heroe en bloques B64V (misma regla que hacer_b64v.py, con la que se
// midieron y probaron las FPS12/13). Cada direccion de mas de 16 KiB se parte en fotogramas en trozos parecidos;
// las direcciones pequenas seguidas se juntan si caben en 16 KiB. Devuelve los inicios de bloque y el final.
func clxCuts(d []byte) []int {
	const B = 16384
	le := binary.LittleEndian
	type sheet struct {
		s, e int
		fr   []int
	}
	var sh []sheet
	ok := len(d) >= 36
	if ok && le.Uint32(d) == 32 {
		offs := make([]int, 8)
		for i := range offs {
			offs[i] = int(le.Uint32(d[4*i:]))
			if offs[i]+4 > len(d) {
				ok = false
			}
		}
		for i := 0; ok && i < 8; i++ {
			s, e := offs[i], len(d)
			if i < 7 {
				e = offs[i+1]
			}
			n := int(le.Uint32(d[s:]))
			if s+4+4*(n+1) > len(d) {
				ok = false
				break
			}
			fr := make([]int, n+1)
			for j := range fr {
				fr[j] = s + int(le.Uint32(d[s+4+4*j:]))
			}
			sh = append(sh, sheet{s, e, fr})
		}
	} else if ok {
		n := int(le.Uint32(d))
		if 4+4*(n+1) <= len(d) {
			fr := make([]int, n+1)
			for j := range fr {
				fr[j] = int(le.Uint32(d[4+4*j:]))
			}
			sh = []sheet{{0, len(d), fr}}
		} else {
			ok = false
		}
	}
	if !ok || len(sh) == 0 { // no es una hoja CLX: bloques de 16 KiB
		var c []int
		for off := 0; off < len(d); off += B {
			c = append(c, off)
		}
		if len(c) == 0 {
			c = append(c, 0)
		}
		return append(c, len(d))
	}
	split := func(s, e int, fr []int) [][2]int {
		if e-s <= B {
			return [][2]int{{s, e}}
		}
		var cuts []int
		for _, c := range fr {
			if s < c && c < e {
				cuts = append(cuts, c)
			}
		}
		for k := (e - s + B - 1) / B; ; k++ {
			var res [][2]int
			a, good := s, true
			for j := 1; j < k; j++ {
				tgt := float64(s) + float64((e-s)*j)/float64(k)
				best, bd := -1, 0.0
				for _, c := range cuts {
					if c > a && c-a <= B {
						dd := math.Abs(float64(c) - tgt)
						if best < 0 || dd < bd {
							best, bd = c, dd
						}
					}
				}
				if best < 0 {
					good = false
					break
				}
				res = append(res, [2]int{a, best})
				a = best
			}
			if good && e-a <= B {
				return append(res, [2]int{a, e})
			}
			if k > 64 { // no deberia pasar (fotogramas de menos de 16 KiB)
				var r [][2]int
				for off := s; off < e; off += B {
					r = append(r, [2]int{off, min(off+B, e)})
				}
				return r
			}
		}
	}
	var out [][2]int
	lastWhole := false
	for i, x := range sh {
		s, e := x.s, x.e
		if i == 0 {
			s = 0 // la cabecera del archivo va con la primera direccion
		}
		if e-s > B {
			out = append(out, split(s, e, x.fr)...)
			continue
		}
		if len(out) > 0 && out[len(out)-1][1] == s && e-out[len(out)-1][0] <= B && lastWhole {
			out[len(out)-1][1] = e
		} else {
			out = append(out, [2]int{s, e})
		}
		lastWhole = true
	}
	c := make([]int, 0, len(out)+1)
	for _, b := range out {
		c = append(c, b[0])
	}
	return append(c, len(d))
}

// clxHalfFrames: hoja CLX (listas por direccion) con la mitad de los fotogramas, contando desde el ultimo
// (que es el cadaver). use = fotogramas que usa el juego (0 = todos los del archivo).
func clxHalfFrames(d []byte, use int) ([]byte, error) {
	if len(d) < 4 {
		return nil, errors.New("CLX corto")
	}
	le := binary.LittleEndian
	first := int(le.Uint32(d))
	if first%4 != 0 || first == 0 || first > len(d) {
		return nil, errors.New("no es una hoja CLX")
	}
	n := first / 4
	var lists [][][]byte
	for i := 0; i < n; i++ {
		o := int(le.Uint32(d[4*i:]))
		end := len(d)
		if i+1 < n {
			end = int(le.Uint32(d[4*(i+1):]))
		}
		if o+4 > end || end > len(d) {
			return nil, errors.New("lista CLX rota")
		}
		l := d[o:end]
		nf := int(le.Uint32(l))
		if 8+4*nf > len(l) {
			return nil, errors.New("lista CLX rota")
		}
		var fr [][]byte
		for k := 0; k < nf; k++ {
			a, b := int(le.Uint32(l[4+4*k:])), int(le.Uint32(l[8+4*k:]))
			if a > b || b > len(l) {
				return nil, errors.New("fotograma CLX roto")
			}
			fr = append(fr, l[a:b])
		}
		if use > 0 && use < len(fr) {
			fr = fr[:use]
		}
		var keep [][]byte
		for k := range fr {
			if (len(fr)-1-k)%2 == 0 {
				keep = append(keep, fr[k])
			}
		}
		lists = append(lists, keep)
	}
	var blobs [][]byte
	for _, fr := range lists {
		nf := len(fr)
		h := 4 + 4*(nf+1)
		b := make([]byte, h)
		le.PutUint32(b, uint32(nf))
		p := h
		for k, f := range fr {
			le.PutUint32(b[4+4*k:], uint32(p))
			p += len(f)
		}
		le.PutUint32(b[4+4*nf:], uint32(p))
		for _, f := range fr {
			b = append(b, f...)
		}
		blobs = append(blobs, b)
	}
	out := make([]byte, 4*n)
	pos := 4 * n
	for i, b := range blobs {
		le.PutUint32(out[4*i:], uint32(pos))
		pos += len(b)
	}
	for _, b := range blobs {
		out = append(out, b...)
	}
	return out, nil
}

// ---------- sonido ----------

type pcm struct {
	ch, rate int
	s        []float64 // muestras intercaladas, en escala de 16 bits
}

func readWav(p string) (*pcm, error) {
	d, err := os.ReadFile(p)
	if err != nil {
		return nil, err
	}
	if len(d) < 12 || string(d[0:4]) != "RIFF" || string(d[8:12]) != "WAVE" {
		return nil, errors.New("no es un WAV")
	}
	var ch, rate, bits, fmtTag int
	var data []byte
	for i := 12; i+8 <= len(d); {
		id := string(d[i : i+4])
		sz := int(binary.LittleEndian.Uint32(d[i+4:]))
		body := d[i+8:]
		if sz > len(body) {
			sz = len(body)
		}
		switch id {
		case "fmt ":
			fmtTag = int(binary.LittleEndian.Uint16(body))
			ch = int(binary.LittleEndian.Uint16(body[2:]))
			rate = int(binary.LittleEndian.Uint32(body[4:]))
			bits = int(binary.LittleEndian.Uint16(body[14:]))
		case "data":
			data = body[:sz]
		}
		i += 8 + sz + sz&1
	}
	if fmtTag != 1 || ch < 1 || (bits != 8 && bits != 16) || data == nil {
		return nil, fmt.Errorf("WAV no soportado (formato %d, %d bits)", fmtTag, bits)
	}
	w := &pcm{ch: ch, rate: rate}
	if bits == 8 {
		w.s = make([]float64, len(data))
		for i, b := range data {
			w.s[i] = (float64(b) - 128) * 256
		}
	} else {
		n := len(data) / 2
		w.s = make([]float64, n)
		for i := 0; i < n; i++ {
			w.s[i] = float64(int16(binary.LittleEndian.Uint16(data[2*i:])))
		}
	}
	// cuadros enteros
	w.s = w.s[:len(w.s)/ch*ch]
	return w, nil
}

func writeWav16(p string, ch, rate int, s []int16) error {
	b := make([]byte, 44+2*len(s))
	copy(b, "RIFF")
	binary.LittleEndian.PutUint32(b[4:], uint32(36+2*len(s)))
	copy(b[8:], "WAVEfmt ")
	binary.LittleEndian.PutUint32(b[16:], 16)
	binary.LittleEndian.PutUint16(b[20:], 1)
	binary.LittleEndian.PutUint16(b[22:], uint16(ch))
	binary.LittleEndian.PutUint32(b[24:], uint32(rate))
	binary.LittleEndian.PutUint32(b[28:], uint32(rate*ch*2))
	binary.LittleEndian.PutUint16(b[32:], uint16(ch*2))
	binary.LittleEndian.PutUint16(b[34:], 16)
	copy(b[36:], "data")
	binary.LittleEndian.PutUint32(b[40:], uint32(2*len(s)))
	for i, v := range s {
		binary.LittleEndian.PutUint16(b[44+2*i:], uint16(v))
	}
	return os.WriteFile(p, b, 0o644)
}

// ulcSafe convierte a wav64 ULC 22050 Hz y baja el volumen (x0,85 cada vez, hasta 6 intentos) si lo
// decodificado llega al tope: en la N64 un pico asi suena como un chirrido (prueba O de la Lite)
func ulcSafe(o *Options, audioconv, src, dst, tmp string, mono bool, quality int) error {
	w, err := readWav(src)
	if err != nil {
		return fmt.Errorf("%s: %v", src, err)
	}
	ch := w.ch
	s := w.s
	if mono && ch == 2 {
		m := make([]float64, len(s)/2)
		for i := range m {
			m[i] = (s[2*i] + s[2*i+1]) / 2
		}
		s, ch = m, 1
	}
	if err := os.MkdirAll(tmp, 0o755); err != nil {
		return err
	}
	base := strings.TrimSuffix(filepath.Base(src), filepath.Ext(src))
	wav := filepath.Join(tmp, base+".wav")
	comp := "2"
	if quality > 0 {
		comp = fmt.Sprintf("2,quality=%d", quality)
	}
	gain := 1.0
	x := make([]int16, len(s))
	for intento := 0; intento < 6; intento++ {
		for i, v := range s {
			r := math.RoundToEven(v * gain)
			if r > 32767 {
				r = 32767
			} else if r < -32768 {
				r = -32768
			}
			x[i] = int16(r)
		}
		if err := writeWav16(wav, ch, w.rate, x); err != nil {
			return err
		}
		args := []string{"-d", "--wav-compress", comp}
		if w.rate != 22050 {
			args = append(args, "--wav-resample", "22050")
		}
		args = append(args, "-o", tmp, wav)
		if err := runLD(o, audioconv, args...); err != nil {
			return fmt.Errorf("audioconv64 %s: %v", src, err)
		}
		dec, err := readWav(filepath.Join(tmp, base+".ulc.wav"))
		if err != nil {
			return fmt.Errorf("%s (decodificado): %v", src, err)
		}
		sat := 0
		for _, v := range dec.s {
			if math.Abs(v) >= 32767 {
				sat++
			}
		}
		if sat == 0 {
			break
		}
		gain *= 0.85
	}
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		return err
	}
	if err := os.Rename(filepath.Join(tmp, base+".wav64"), dst); err != nil {
		return err
	}
	os.Remove(wav)
	os.Remove(filepath.Join(tmp, base+".ulc.wav"))
	return nil
}

func liteAudio(o *Options, audioconv, work, fs string, files []liteFile, prog func(int)) error {
	var list []liteFile
	for _, f := range files {
		if f.kind == lkUlc || f.kind == lkUlcQ20 || f.kind == lkUlcMono {
			list = append(list, f)
		}
	}
	var mu sync.Mutex
	var firstErr error
	done := 0
	jobs := make(chan int)
	var wg sync.WaitGroup
	for w := 0; w < workers(); w++ {
		wg.Add(1)
		go func(w int) {
			defer wg.Done()
			tmp := filepath.Join(work, fmt.Sprintf("a%d", w))
			for i := range jobs {
				f := list[i]
				q := 0
				if f.kind == lkUlcQ20 {
					q = 20
				}
				err := ulcSafe(o, audioconv, f.src, filepath.Join(fs, "diabdat", filepath.FromSlash(f.rel)), tmp, f.kind == lkUlcMono, q)
				mu.Lock()
				if err != nil && firstErr == nil {
					firstErr = err
				}
				done++
				if done%40 == 0 {
					prog(done * 100 / len(list))
				}
				mu.Unlock()
			}
		}(w)
	}
	for i := range list {
		mu.Lock()
		stop := firstErr != nil
		mu.Unlock()
		if stop {
			break
		}
		jobs <- i
	}
	close(jobs)
	wg.Wait()
	if firstErr == nil {
		o.logf(tr("    %d sonidos", "    %d sounds"), len(list))
	}
	return firstErr
}

// ---------- cinematicas ----------

// cineKbps: kbps para ffmpeg; si hay un objetivo calculado para esta cinematica, ese; si no, los de siempre
func cineKbps(objetivo map[string]int, name string, kbps int) int {
	if k, ok := objetivo[name]; ok && k < kbps {
		return k
	}
	return kbps
}

// m1vKbps: kbps reales de un .m1v (bytes * 8 / duracion). La duracion sale de contar las cabeceras de imagen
// (00 00 01 00) a 30 fps, que es como se convierten todas (cineVF).
func m1vKbps(p string) float64 {
	d, err := os.ReadFile(p)
	if err != nil || len(d) < 4 {
		return 0
	}
	n := 0
	for i := 0; i+3 < len(d); i++ {
		if d[i] == 0 && d[i+1] == 0 && d[i+2] == 1 && d[i+3] == 0 {
			n++
			i += 3
		}
	}
	if n == 0 {
		return 0
	}
	seg := float64(n) / 30.0
	return float64(len(d)) * 8 / 1000 / seg
}

// cineVideoBytes: bytes de video de las cinematicas que se pueden rehacer (todas menos el logo)
func cineVideoBytes(dir string) int64 {
	var t int64
	m, _ := filepath.Glob(filepath.Join(dir, "*.m1v"))
	for _, f := range m {
		if strings.EqualFold(filepath.Base(f), "logo.m1v") {
			continue
		}
		if st, err := os.Stat(f); err == nil {
			t += st.Size()
		}
	}
	return t
}

func liteCine(o *Options, tools map[string]string, src, dst, name string, kbps int) error {
	tmpLog := filepath.Join(dst, "pase_"+name)
	null := "/dev/null"
	if exeSuffix != "" {
		null = "NUL"
	}
	k := fmt.Sprintf("%dk", kbps)
	base := []string{"-hide_banner", "-v", "error", "-y", "-i", src, "-an", "-vf", cineVF,
		"-c:v", "mpeg1video", "-b:v", k, "-maxrate", k, "-bufsize", "640k", "-bf", "2",
		"-trellis", "2", "-mbd", "rd", "-cmp", "rd", "-subcmp", "rd", "-intra_matrix", cineMatrix}
	out := filepath.Join(dst, name+".m1v")
	p1 := append(append([]string{}, base...), "-pass", "1", "-passlogfile", tmpLog, "-f", "null", null)
	p2 := append(append([]string{}, base...), "-pass", "2", "-passlogfile", tmpLog, "-f", "mpeg1video", out)
	if err := runTool(o, tools["ffmpeg"], p1...); err != nil {
		return fmt.Errorf(tr("ffmpeg falló con %s (paso 1): %v", "ffmpeg failed with %s (pass 1): %v"), name, err)
	}
	if err := runTool(o, tools["ffmpeg"], p2...); err != nil {
		return fmt.Errorf(tr("ffmpeg falló con %s (paso 2): %v", "ffmpeg failed with %s (pass 2): %v"), name, err)
	}
	os.Remove(tmpLog + "-0.log")
	os.Remove(tmpLog + "-0.log.mbtree")
	// sonido: IMA 22 kHz mono -> wav64 ULC (loopdend no tiene)
	wav := filepath.Join(dst, name+".wav")
	os.Remove(wav)
	_ = runTool(o, tools["ffmpeg"], "-hide_banner", "-v", "quiet", "-y", "-i", src, "-vn", "-ac", "1", "-ar", "22050",
		"-c:a", "adpcm_ima_wav", wav)
	if st, err := os.Stat(wav); err == nil && st.Size() >= 100 {
		if err := runLD(o, tools["audioconv64"], "--wav-compress", "2", "-o", dst, wav); err != nil {
			return fmt.Errorf("audioconv64 %s: %v", name, err)
		}
	}
	os.Remove(wav)
	return nil
}

// lowerTree pasa a minusculas los nombres de archivos y carpetas
func lowerTree(root string) error {
	var paths []string
	filepath.Walk(root, func(p string, info os.FileInfo, err error) error {
		if err == nil && p != root {
			paths = append(paths, p)
		}
		return nil
	})
	// de lo mas profundo a lo mas alto
	sort.Slice(paths, func(i, j int) bool { return len(paths[i]) > len(paths[j]) })
	for _, p := range paths {
		b := filepath.Base(p)
		l := strings.ToLower(b)
		if l != b {
			np := filepath.Join(filepath.Dir(p), l)
			tmp := np + ".tmp_minus"
			if err := os.Rename(p, tmp); err != nil {
				return err
			}
			if err := os.Rename(tmp, np); err != nil {
				return err
			}
		}
	}
	return nil
}

const leemeLite = "BELIAL 64 LITE v1.0.2 - Diablo para Nintendo 64 (por Vanar)\r\n" +
	"=========================================================\r\n\r\n" +
	"belial64_lite.z64 es una ROM de 64 MB con todo el juego dentro: no necesita tarjeta SD.\r\n" +
	"1. Cópiala a tu cartucho (EverDrive 64 / ED64 Plus, otro flashcart, o grábala en un cartucho\r\n" +
	"   de reproducción de 64 MB).\r\n" +
	"2. Pon el Expansion Pak en la consola (obligatorio).\r\n" +
	"3. Partidas: en el cartucho (FlashRAM o SRAM) o en el Controller Pak (Settings > Tipo de guardado).\r\n" +
	"   En la EverDrive usa \"force flash\" o \"force sram\", nunca \"sram 128\". Pulsa RESET antes de apagar.\r\n\r\n" +
	"La ROM contiene datos sacados de TU DIABDAT.MPQ: es para tu uso personal. No la compartas ni la\r\n" +
	"subas a internet.\r\n\r\n" +
	"Belial 64 es un proyecto no oficial hecho por un fan, gratuito y de libre distribución.\r\n" +
	"No está afiliado ni respaldado por Blizzard Entertainment ni por Nintendo.\r\n" +
	"Diablo es una marca de Blizzard Entertainment. Nintendo 64 es una marca de Nintendo.\r\n"

const readmeLite = "BELIAL 64 LITE v1.0.2 - Diablo for Nintendo 64 (by Vanar)\r\n" +
	"=======================================================\r\n\r\n" +
	"belial64_lite.z64 is a 64 MB ROM with the whole game inside: no SD card needed.\r\n" +
	"1. Copy it to your cartridge (EverDrive 64 / ED64 Plus, another flashcart, or flash it to a\r\n" +
	"   64 MB reproduction cartridge).\r\n" +
	"2. Put the Expansion Pak in the console (required).\r\n" +
	"3. Saves: on the cartridge (FlashRAM or SRAM) or on the Controller Pak (Settings > Save Type).\r\n" +
	"   On the EverDrive use \"force flash\" or \"force sram\", never \"sram 128\". Press RESET before\r\n" +
	"   turning the console off.\r\n\r\n" +
	"The ROM contains data taken from YOUR DIABDAT.MPQ: it is for your personal use only. Do not share\r\n" +
	"it or upload it to the internet.\r\n\r\n" +
	"Belial 64 is an unofficial fan project, free and freely distributed.\r\n" +
	"It is not affiliated with or endorsed by Blizzard Entertainment or Nintendo.\r\n" +
	"Diablo is a trademark of Blizzard Entertainment. Nintendo 64 is a trademark of Nintendo.\r\n"

// liteFingerprint: md5 de la lista ordenada "ruta md5" de todo el disco menos n64/cine (ffmpeg cambia segun la version).
// Sirve para comprobar que un PC armo exactamente los mismos datos que la nube.
func liteFingerprint(root string) (string, int, error) {
	var lines []string
	err := filepath.Walk(root, func(p string, info os.FileInfo, err error) error {
		if err != nil || info.IsDir() {
			return err
		}
		rel, _ := filepath.Rel(root, p)
		rel = filepath.ToSlash(rel)
		if strings.HasPrefix(rel, "n64/cine/") {
			return nil
		}
		d, err := os.ReadFile(p)
		if err != nil {
			return err
		}
		h := md5.Sum(d)
		lines = append(lines, rel+" "+hex.EncodeToString(h[:]))
		return nil
	})
	if err != nil {
		return "", 0, err
	}
	sort.Strings(lines)
	h := md5.Sum([]byte(strings.Join(lines, "\n")))
	return hex.EncodeToString(h[:])[:16], len(lines), nil
}
