"""Exercise the actual Wayland overlay with canned local IPC data.

Usage: python3 tools/measure_overlay.py build/overlay directory [--screenshots | --callbacks-only]
The screenshot pass expects DP-1 at 2560x1440, scale 1, with the test
wallpaper already displayed. Only the centre crop is retained.
"""
import argparse
import csv
import json
import os
from pathlib import Path
import select
import subprocess
import tempfile
import threading
import time

from frame_trace import trace


def rows(mode):
    apps = ["Firefox", "Arquivos", "Vídeos", "Música", "Ajustes", "Gravador", "Prévia",
            "Calculadora", "Calendário", "Relógio", "Notas", "Documentos", "PDF", "Downloads",
            "Câmera", "Fotos", "Captura", "Cores", "Tela", "Fontes", "Chromium",
            "Terminal", "Monitor", "Discos", "Bluetooth", "Rede", "Impressora", "Ajuda"]
    icons = ("firefox system-file-manager cutefish-videoplayer cutefish-music preferences-system "
             "cutefish-voice-memos cutefish-preview cutefish-calculator office-calendar cutefish-clock "
             "text-editor folder-documents application-pdf folder-download camera-photo folder-images "
             "cutefish-screenshot preferences-color preferences-desktop-display preferences-desktop-font "
             "chromium utilities-terminal utilities-system-monitor gnome-disks bluetooth preferences-system-network "
             "printer help-browser").split()
    if mode == 1:
        return [dict(title=name, icon=icon) for name, icon in zip(apps, icons)]
    if mode == 3:
        actions = [
            ("Enviar mensagem", "preferences-desktop-notification", "Mensagens"),
            ("Iniciar timer", "cutefish-clock", "Relógio"),
            ("Criar nota", "text-editor", "Notas"),
            ("Enviar e-mail", "preferences-system-network", "E-mail"),
            ("Novo evento", "office-calendar", "Calendário"),
            ("Abrir ajustes", "preferences-system", "Sistema"),
            ("Esvaziar lixeira", "user-trash", "Arquivos"),
            ("Bloquear tela", "system-lock-screen", "Sessão"),
            ("Reiniciar", "preferences-desktop-screensaver", "Sessão"),
        ]
        return [dict(title=t, icon=ic, detail=d, action=True) for t, ic, d in actions]
    if mode == 4:
        clips = [
            ("relatorio_2026.pdf", "application-pdf", "PDF · Copiado há 2 min"),
            ("https://example.org/docs", "firefox", "Link · Firefox · Há 5 min"),
            ("2560×1440 @ 120 Hz", "preferences-desktop-display", "Texto · Ajustes · Há 12 min"),
            ("captura_tela.png", "cutefish-screenshot", "Imagem PNG · 1,4 MB · Há 18 min"),
            ("Anotações da reunião", "text-editor", "Texto · Notas · Há 24 min"),
            ("git rebase --exec ...", "utilities-terminal", "Comando · Terminal · Há 31 min"),
            ("reuniao-produto@exemplo.br", "preferences-desktop-notification", "E-mail · Há 40 min"),
            ("Pasta Projetos", "folder-documents", "Pasta · Arquivos · Há 1 h"),
            ("ssh usuario@servidor.local", "utilities-terminal", "Comando · Terminal · Há 2 h"),
        ]
        return [dict(title=t, icon=ic, detail=d, action=False) for t, ic, d in clips]
    typed = [
        ("Termômetro", "preferences-color", "Aplicativo · Clima e temperatura", False),
        ("templates", "folder-templates", "19/12/2026, 14:20 · Pasta Pessoal", False),
        ("Temporizador", "cutefish-clock", "Relógio · Iniciar contagem", True),
        ("Temperatura hoje — 24 °C", "firefox", "previsao.local · Visitado hoje", False),
        ("Temporada 2026.pdf", "application-pdf", "Documentos · 2,1 MB", False),
        ("Tempo de tela", "preferences-desktop-display", "Ajustes · Uso diário", False),
        ("Template de relatório.odt", "text-editor", "Documentos · Editado ontem", False),
        ("Limpar temporários", "user-trash", "Ação do sistema", True),
        ("Tempestades no Sudeste", "chromium", "noticias.local · Ontem", False),
    ]
    return [dict(title=t, icon=ic, detail=d, action=act) for t, ic, d, act in typed]


def filters_for(mode):
    if mode != 0:
        return []
    return [
        dict(key="all", title="Todos"),
        dict(key="apps", title="Apps"),
        dict(key="files", title="Arquivos"),
        dict(key="folders", title="Pastas"),
        dict(key="actions", title="Ações"),
        dict(key="web", title="Web"),
    ]


def capture(folder, name):
    with tempfile.TemporaryDirectory() as tmp:
        path = tmp + "/display.png"
        subprocess.run(["cutefish-screenshot", "--output", "DP-1", path], check=True, timeout=5)
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", path, "-vf",
                        "crop=960:760:800:148", "-frames:v", "1", str(folder / (name + ".png"))], check=True)


def exercise(binary, folder, screenshots, callbacks_only=False, scenario=None):
    folder.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    if not screenshots:
        env["GALANTIS_SEARCH_FRAME_TRACE"] = "1"
        if callbacks_only:
            env.pop("WAYLAND_DEBUG", None)
        else:
            env["WAYLAND_DEBUG"] = "client"
    if scenario:
        for flag, off in (("GG_NO_CONTENT_BLUR", scenario in ("b", "d")),
                          ("GG_NO_GLASS", scenario in ("c", "d"))):
            env.pop(flag, None)
            if off:
                env[flag] = "1"
    gpu = {}
    records = []
    callbacks = []

    def consume():
        prepared = ""
        for line in proc.stderr:
            if line.startswith("GG_GPU "):
                _, tick, a, b = line.split()
                gpu[tick] = (a, b, int(b)-int(a))
            elif line.startswith("GG_DEVICE "):
                print(line.strip())
            elif line.startswith("GG_PREPARE "):
                prepared = line.split()[1]
            elif line.startswith("GG_DRAW ") and callbacks:
                callbacks[-1][-1] = line.split()[1]
            elif line.startswith("GG_FRAME "):
                callbacks.append([stage, *line.split()[1:], prepared, ""])
                records.append(line)
            elif "wp_presentation_feedback#" in line:
                records.append(line)
            elif "wl_output#" in line and ".mode(" in line:
                print(line.strip())

    def send(**data):
        print(json.dumps(data), file=proc.stdin, flush=True)

    def start(name):
        nonlocal stage
        stage = name
        records.append("GG_STAGE " + name)

    def wait(seconds):
        # Only fixture input is paced here. The overlay runs on compositor callbacks.
        time.sleep(seconds)
        if screenshots and stage != "close":
            capture(folder, stage)

    stage = "open"
    proc = subprocess.Popen([binary], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)
    reader = threading.Thread(target=consume)
    reader.start()
    try:
        send(op="show")
        wait(.55)
        start("menu")
        send(op="menu", show=True)
        wait(.55)
        for name, mode in (("grid", 1), ("list", 3), ("clipboard", 4), ("typing", 0)):
            start(name)
            send(op="show", mode=mode, text="temp" if mode == 0 else "")
            if not select.select([proc.stdout], [], [], 4)[0]:
                raise TimeoutError("query missing in " + name)
            req = json.loads(proc.stdout.readline())
            while req["op"] != "query":  # the overlay may report its status first
                req = json.loads(proc.stdout.readline())
            assert req["op"] == "query" and req["mode"] == mode
            sections = [dict(title=name, items=list(range(i*7, i*7+7))) for i, name in
                        enumerate(["Utilitários", "Produtividade", "Criatividade", "Outros"])]
            sections.insert(0, dict(title="Sugestões", suggested=True, items=list(range(7))))
            send(op="results", id=req["id"], rows=rows(mode), sections=sections, filters=filters_for(mode))
            wait(.60)
        start("question")
        send(op="show", text="Como vai o tempo?", simulate_answers=True)
        wait(.55)
        start("working")
        send(op="ask")
        began = time.monotonic()
        if screenshots:
            wait(.75)
        for name, at in (("searching", 1.589), ("response", 4.084)):
            time.sleep(max(0, began + at - time.monotonic()))
            start(name)
            if screenshots:
                wait(.65 if name == "searching" else 1.5)
        if not screenshots:
            wait(1.6)
        start("close")
        send(op="close")
        wait(.45)
    finally:
        proc.stdin.close()
        proc.wait(timeout=5)
        reader.join()
        if not screenshots:
            if not callbacks_only:
                with (folder / "presentation.csv").open("w") as out:
                    trace(records, out)
            with (folder / "callbacks.csv").open("w") as out:
                writer = csv.writer(out, lineterminator="\n")
                writer.writerow("stage tick_ns refresh_ns rendered presented discarded card_w card_h pill_x pill_y pill_w pill_h prepared_ns drawn_ns".split())
                writer.writerows(callbacks)
            if gpu:
                with (folder / "gpu.csv").open("w") as out:
                    writer = csv.writer(out, lineterminator="\n")
                    writer.writerow("stage tick_ns start_gpu_ns end_gpu_ns gpu_ns".split())
                    for row in callbacks:
                        if row[1] in gpu:
                            writer.writerow([*row[:2], *gpu[row[1]]])
    if scenario and not gpu:
        raise RuntimeError("No GPU timestamps. Use overlay_probe with GL_EXT_disjoint_timer_query")
    if proc.returncode:
        raise RuntimeError(f"overlay exited with {proc.returncode}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary")
    parser.add_argument("directory", type=Path)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--screenshots", action="store_true")
    group.add_argument("--callbacks-only", action="store_true")
    group.add_argument("--matrix", action="store_true",
                       help="Run overlay_probe twice per case, in opposite order")
    args = parser.parse_args()
    if args.matrix:
        for run, order in enumerate(("abcd", "dcba"), 1):
            for case in order:
                print("Run", run, "case", case, flush=True)
                exercise(args.binary, args.directory / f"{case}{run}", False, scenario=case)
    else:
        exercise(args.binary, args.directory, args.screenshots, args.callbacks_only)
