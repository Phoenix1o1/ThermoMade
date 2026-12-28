#!/usr/bin/env python3
"""Browser test of the base's web page against the mock API (needs: pip install playwright, then
playwright install chromium — or an installed Microsoft Edge / Chrome is used). Starts the mock
itself. Usage: test_page.py [--shots DIR]"""
import json, os, subprocess, sys, tempfile, time, urllib.request
from playwright.sync_api import sync_playwright

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = 8097
U = f"http://localhost:{PORT}"
shots = sys.argv[sys.argv.index("--shots") + 1] if "--shots" in sys.argv else None


def mock(c, v=None):
    data = f"c={c}" + ("" if v is None else f"&v={v}")
    urllib.request.urlopen(urllib.request.Request(U + "/api/cmd", data=data.encode()))


def launch(p):
    try:
        return p.chromium.launch()
    except Exception:
        for ch in ("msedge", "chrome"):
            try:
                return p.chromium.launch(channel=ch)
            except Exception:
                pass
        raise


srv = subprocess.Popen([sys.executable, os.path.join(HERE, "mock_server.py"), str(PORT), "--boot"], stdout=subprocess.DEVNULL)
try:
    time.sleep(1.0)
    errs = []
    with sync_playwright() as p:
        b = launch(p)
        pg = b.new_page(viewport={"width": 400, "height": 820}, device_scale_factor=2)
        pg.on("pageerror", lambda e: errs.append(str(e)))
        pg.on("console", lambda m: errs.append(m.text) if m.type == "error" and "503" not in m.text else None)
        pg.goto(U)
        pg.wait_for_timeout(600)
        assert "avviando" in pg.inner_text("#conn"), pg.inner_text("#conn")   # first polls: 503 starting
        pg.wait_for_timeout(4200)
        assert not pg.is_visible("#conn")
        assert pg.inner_text("#t").startswith("19.6"), pg.inner_text("#t")
        assert pg.inner_text("#clock") != "--:--", "phone time not sent"
        assert "Riscaldamento: chiude tra" in pg.inner_text("#status")
        assert "Umid. 41%" in pg.inner_text("#rh")
        if shots:
            pg.screenshot(path=os.path.join(shots, "web_home.png"))
        # setpoint: the shown value must not jump back while the change is in flight
        pg.click("text=+")
        assert pg.inner_text("#sp") == "20.5°", pg.inner_text("#sp")
        pg.click("text=+")
        assert pg.inner_text("#sp") == "21.0°", pg.inner_text("#sp")
        pg.wait_for_timeout(2500)
        assert pg.inner_text("#sp") == "21.0°", pg.inner_text("#sp")
        # open-window pause banner + resume
        mock("window", 1)
        pg.wait_for_timeout(2300)
        assert pg.is_visible("#resume") and "Finestra" in pg.inner_text("#banner"), pg.inner_text("#banner")
        if shots:
            pg.screenshot(path=os.path.join(shots, "web_window.png"))
        pg.click("#resume")
        pg.wait_for_timeout(1200)
        assert not pg.is_visible("#banner")
        mock("held", 1)
        pg.wait_for_timeout(2300)
        assert pg.inner_text("#held") == "(stima)" and "muto" in pg.inner_text("#banner")
        mock("held", 0)
        pg.click("#m3")
        pg.wait_for_timeout(900)
        assert pg.inner_text("#m3") == "ARRIVO"
        pg.click("#m3")
        pg.wait_for_timeout(900)
        assert "ARRIVO" in pg.inner_text("#mode")
        pg.click("#off")
        assert pg.inner_text("#off") == "Sicuro?"
        # settings
        pg.click("text=Impostazioni")
        pg.click("text=Parametri avanzati")
        pg.wait_for_timeout(600)
        inp = pg.locator("#ptab input").nth(1)
        inp.fill("0.8")
        inp.dispatch_event("change")
        pg.wait_for_timeout(300)
        assert "kp" in pg.inner_text("#toast"), pg.inner_text("#toast")
        pg.select_option("#prof", "0")
        pg.fill("#sd", "07:00")
        pg.click("text=Applica orario")
        pg.click("summary:has-text('LED di stato')")
        assert pg.input_value("#lbr") == "40"
        pg.fill("#lbr", "90")
        pg.click("text=Applica LED")
        pg.click("summary:has-text('Risparmio energetico')")
        pg.fill("#ptx", "11")
        pg.click("#cfg details:has-text('Risparmio') button")
        pg.click("summary:has-text('Sensore stanza')")
        assert "batteria 72%" in pg.inner_text("#nodeinfo"), pg.inner_text("#nodeinfo")
        assert pg.is_disabled("#otabtn")
        pg.click("#pair")
        pg.wait_for_timeout(900)
        assert "aperto" in pg.inner_text("#pair")
        pg.click("summary:has-text('File e aggiornamenti')")
        pg.wait_for_timeout(600)
        names = pg.locator("#flist a").all_inner_texts()
        assert names[0] == "sim-2026-12-04.csv" and "2026-12-05.csv" in names, names
        assert "path=%2Flog%2F" in pg.get_attribute("#flist a >> nth=0", "href")
        assert pg.is_disabled("#ubtn") and "bloccati" in pg.inner_text("#otastate")
        mock("ota")
        pg.wait_for_timeout(2300)
        assert not pg.is_disabled("#ubtn")
        f = tempfile.NamedTemporaryFile(suffix=".bin", prefix="heltec8_new_", delete=False)
        f.write(b"\xe9" + b"\0" * 2000)
        f.close()
        pg.set_input_files("#uf", f.name)
        pg.click("#ubtn")
        pg.wait_for_timeout(1200)
        assert "Caricato" in pg.inner_text("#umsg"), pg.inner_text("#umsg")
        assert os.path.basename(f.name) in pg.locator("#flist a").all_inner_texts()
        pg.click("#sdbtn")
        assert pg.is_visible("#ask")
        pg.click("#ask >> text=Sì")
        pg.wait_for_timeout(500)
        pg.click("summary:has-text('Sensore stanza')")   # close it again
        pg.click("summary:has-text('Sensore stanza')")
        pg.click("#otabtn")
        pg.click("#ask >> text=Sì")
        pg.set_input_files("#fw", f.name)
        pg.click("#fwbtn")
        pg.wait_for_timeout(800)
        assert "riavvia" in pg.inner_text("#fwmsg"), pg.inner_text("#fwmsg")
        pg.click("summary:has-text('Azzera apprendimento')")
        pg.click("#rl4")
        assert pg.is_visible("#ask")
        pg.click("#ask >> text=No")
        pg.click("#rl4")
        pg.click("#ask >> text=Sì")
        pg.wait_for_timeout(800)
        # planned return
        pg.click("summary:has-text('Ritorno programmato')")
        pg.wait_for_timeout(300)
        assert pg.input_value("#retat").endswith("18:00"), pg.input_value("#retat")
        assert pg.input_value("#retlead") == "18"
        pg.fill("#retat", "2020-01-01T10:00")
        pg.click("text=VIA fino a questa data")
        assert "futura" in pg.inner_text("#toast")
        day = time.strftime("%Y-%m-%dT18:00", time.localtime(time.time() + 5 * 86400))
        pg.fill("#retat", day)
        pg.click("text=VIA fino a questa data")
        pg.wait_for_timeout(2600)
        assert pg.inner_text("#rettxt").startswith("Ritorno: "), pg.inner_text("#rettxt")
        if shots:
            pg.evaluate("document.getElementById('cfg').open=false;scrollTo(0,500)")
            pg.wait_for_timeout(1500)
            pg.screenshot(path=os.path.join(shots, "web_return.png"))
            pg.evaluate("document.getElementById('cfg').open=true")
        pg.click("#retoff")
        pg.wait_for_timeout(2600)
        assert "Nessun" in pg.inner_text("#rettxt") and pg.is_disabled("#retoff")
        # network settings
        pg.click("summary:has-text('Rete (Internet)')")
        pg.wait_for_timeout(500)
        assert pg.inner_text("#nettxt") == "Spenta"
        pg.fill("#wssid", "Ripetitore 4G")
        pg.fill("#wpass", "corta")
        pg.click("text=Salva Wi-Fi")
        pg.wait_for_timeout(300)
        assert "8 a 63" in pg.inner_text("#toast"), pg.inner_text("#toast")
        pg.fill("#wpass", "lunga abbastanza&+")
        pg.click("text=Salva Wi-Fi")
        pg.wait_for_timeout(1100)
        assert pg.input_value("#wssid") == "Ripetitore 4G" and pg.input_value("#wpass") == ""   # never shown again
        pem = "host = casa.example.org\nuser = base\npass = a+b=c&d\n-----BEGIN CERTIFICATE-----\nMII+/=\n-----END CERTIFICATE-----\n"
        pg.fill("#vtext", pem)
        pg.click("text=Salva server")
        pg.wait_for_timeout(1100)
        assert pg.input_value("#vhost") == "casa.example.org" and pg.input_value("#vtext") == ""
        pg.click("#neton")
        pg.wait_for_timeout(2800)
        assert "Collegata" in pg.inner_text("#nettxt") and pg.inner_text("#neton") == "Spegni rete"
        if shots:
            pg.locator("#net").screenshot(path=os.path.join(shots, "web_net.png"))
        pg.fill("#vhost", "nuovo.example.org")
        pg.click("text=Cambia indirizzo")
        pg.wait_for_timeout(1100)
        assert "nuovo.example.org:8883" in pg.inner_text("#netinfo")
        if shots:   # Impostazioni with only "File e aggiornamenti" open, toast gone
            pg.evaluate("[].forEach.call(document.querySelectorAll('#cfg details'),d=>{d.open=d.id=='files'})")
            pg.wait_for_timeout(3600)
            pg.screenshot(path=os.path.join(shots, "web_settings.png"), full_page=True)
        log = json.load(urllib.request.urlopen(U + "/_log"))
        sent = [(p_, q.get("c") or q.get("dir") or q.get("name") or "upload") for p_, q in log]
        for want in [("/api/cmd", "time"), ("/api/cmd", "sp"), ("/api/cmd", "mode"), ("/api/cmd", "arrive"),
                     ("/api/set", "kp"), ("/api/cmd", "sched"), ("/api/cmd", "profile"), ("/api/cmd", "pair"),
                     ("/api/cmd", "window_resume"), ("/api/cmd", "led"), ("/api/cmd", "power"), ("/api/cmd", "fw_sd"),
                     ("/api/cmd", "node_ota"), ("/api/cmd", "reset_learning"), ("/api/upload", "fw"), ("/api/update", "upload")]:
            assert want in sent, f"missing request {want}; got {sent}"
        rl = [q for p_, q in log if q.get("c") == "reset_learning"]
        assert len(rl) == 1 and rl[0]["v"] == "4", rl   # "No" in the confirm box sent nothing
        nets = [q for p_, q in log if p_ == "/api/net"]
        assert [q["a"] for q in nets] == ["wifi", "wifi", "vps", "on", "host"], nets
        assert nets[1]["pass"] == "lunga abbastanza&+" and nets[2]["text"].replace("\r", "") == pem, nets
        led = next(q for p_, q in log if q.get("c") == "led")
        assert led["br"] == "90" and "v" not in led, led
        # lost connection: banner after two failed polls
        srv.terminate()
        srv.wait()
        pg.wait_for_timeout(5000)
        assert "non raggiungibile" in pg.inner_text("#conn"), pg.inner_text("#conn")
        b.close()
    errs = [e for e in errs if "Failed to load resource" not in e and "ERR_CONNECTION_REFUSED" not in e]
    assert not errs, errs
    print("web page test OK:", len(log), "requests")
finally:
    srv.terminate()
