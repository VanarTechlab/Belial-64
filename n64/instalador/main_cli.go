//go:build !gui

package main

// preparar_sd: la misma instalacion que la ventana, pero desde la consola.
// Uso: preparar_sd [--lite | --clasica] [--en] [--trabajo CARPETA] [--conservar] DIABDAT.MPQ CARPETA_DESTINO
//      --lite (por defecto): arma belial64_lite.z64 (ROM de 64 MB, sin SD)
//      --clasica: carpeta devilutionx + belial64.z64 para la SD
//      (con "-" en vez del MPQ, la clasica usa el diabdat que ya este en CARPETA_DESTINO\devilutionx)

import (
	"fmt"
	"os"
	"path/filepath"
)

func main() {
	args := []string{}
	lite := true
	work := ""
	keep := false
	for i := 1; i < len(os.Args); i++ {
		switch a := os.Args[i]; a {
		case "--lite":
			lite = true
		case "--clasica", "--classic":
			lite = false
		case "--en":
			gLang = "en"
		case "--trabajo", "--work":
			if i+1 < len(os.Args) {
				i++
				work = os.Args[i]
			}
		case "--conservar", "--keep":
			keep = true
		case "--sin-cinematicas":
			// v1.0: las cinematicas se convierten siempre
		default:
			args = append(args, a)
		}
	}
	if len(args) != 2 {
		fmt.Println(tr("Uso: preparar_sd [--lite | --clasica] [--en] DIABDAT.MPQ CARPETA_DESTINO",
			"Usage: preparar_sd [--lite | --classic] [--en] DIABDAT.MPQ DESTINATION_FOLDER"))
		os.Exit(2)
	}
	exe, _ := os.Executable()
	o := &Options{Base: filepath.Dir(exe), MPQ: args[0], Dest: args[1], Cinematicas: true, Lite: lite,
		Work: work, KeepWork: keep, Log: func(s string) { fmt.Println(s) }}
	if b := os.Getenv("BELIAL64_BASE"); b != "" {
		o.Base = b
	}
	if o.MPQ == "-" {
		o.MPQ = ""
	}
	if err := Run(o); err != nil {
		fmt.Println("\n*** ERROR:", err)
		os.Exit(1)
	}
}
