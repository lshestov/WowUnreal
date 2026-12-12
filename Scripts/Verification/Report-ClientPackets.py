"""Join source inventories, completed native runs and editor results by channel, direction and opcode."""
import argparse
from collections import Counter
from html import escape
import json
import os
from pathlib import Path
from urllib.parse import quote


DIRECTIONS = {"client_to_server": "tx", "server_to_client": "rx"}
MISSING = {"no_static_path", "opposite_direction", "explicit_skip", "no_op", "event_only", "possible_handler", "range_dispatch", "qa_only"}
STATES = {"no_static_path": "Путь не найден", "opposite_direction": "Другое направление", "explicit_skip": "Явный пропуск",
          "no_op": "Пустой обработчик", "event_only": "Только событие", "possible_handler": "Возможный обработчик",
          "range_dispatch": "Общий диапазон движения", "qa_only": "Только тестовый клиент", "send_path": "Есть отправка",
          "decoded_or_dispatched": "Есть обработка или передача дальше", "paths_on_both_sides": "Есть обе стороны"}


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def load_reviews(paths):
    reviews = []
    for path in paths:
        for review in load(path)["reviews"]:
            # Early vehicle and transport ledgers used a second spelling.
            if review["status"] == "reviewed_partial":
                review["status"] = "partial"
            if review["status"] not in {"reviewed_match", "partial", "discrepancy", "envelope_only"}:
                raise ValueError(f"{path}: unknown field status for {review['name']}: {review['status']}")
            reviews.append(review)
    return reviews


def index_runs(report):
    result = {}
    for item in report["observations"]:
        key = item["channel"], item["direction"], item["opcode"]
        if key in result or item["count"] <= 0:
            raise ValueError(f"Invalid observation for {key}")
        if key[0] == "world" and sum(item["sizes"].values()) != item["count"]:
            raise ValueError(f"Frame count differs from size samples for {key}")
        result[key] = item
    return result


def check_sizes(rule, observation):
    if not rule or not observation:
        return None
    discrepancies = {}
    for size, count in observation["sizes"].items():
        size = int(size)
        if "sizes" in rule:
            valid = size in rule["sizes"]
        else:
            valid = size >= rule["min"]
            if "stride" in rule:
                valid = valid and (size - rule.get("base", rule["min"])) % rule["stride"] == 0
        if not valid:
            discrepancies[str(size)] = count
    return {"frames_checked": observation["count"], "different_sizes": discrepancies}


def empty_row(key, name):
    channel, direction, number = key
    return {"channel": channel, "direction": direction, "opcode": number, "hex": f"0x{number:04X}", "name": name,
            "client_state": "no_static_path", "client_sites": [], "reference": None, "server_sites": [], "fixtures": []}


def merge(world, checks, current, historical, editor, shapes, reviews):
    rows = {}
    for item in world["rows"]:
        if item["name"] == "NULL_OPCODE":
            continue
        for label, direction in DIRECTIONS.items():
            details = item[label]
            key = "world", direction, item["number"]
            if details["state"] == "opposite_direction" and key not in current and key not in historical:
                continue
            row = empty_row(key, item["name"])
            row.update(client_state=details["state"], client_sites=details["sites"],
                       reference=details["reference"],
                       server_sites=item["server"]["registrations"] if direction == "tx" else item["server"]["writer_sites"],
                       definition=item["server"]["definition"])
            rows[key] = row

    for item in checks["auth"]["packets"]:
        key = "auth", DIRECTIONS[item["direction"]], item["opcode"]
        row = empty_row(key, item["name"])
        row.update(client_state=item["status"], client_sites=item["client"], server_sites=item["server"],
                   reference=item["phase"])
        rows[key] = row
    for key in current.keys() | historical.keys():
        if key not in rows:
            rows[key] = empty_row(key, "UNMAPPED")

    for test in checks["world_checks"]["evidence"]:
        key = "world", DIRECTIONS[test["direction"]], test["opcode"]
        if key not in rows:
            row = empty_row(key, (test["server_names"] or ["UNMAPPED"])[0])
            rows[key] = row
        rows[key]["fixtures"].append({**test, "editor_state": editor.get(test["automation_test"])})
    by_name = {(row["channel"], row["name"], row["direction"]): key for key, row in rows.items()}
    rules = {}
    for shape in shapes["contracts"]:
        key = by_name["world", shape["name"], shape["direction"]]
        if key in rules or ("sizes" in shape) == ("min" in shape):
            raise ValueError(f"Ambiguous size contract for {key}")
        rules[key] = shape
    reviewed = {}
    for review in reviews:
        key = by_name[review.get("channel", "world"), review["name"], review["direction"]]
        if key in reviewed:
            raise ValueError(f"Duplicate field review for {key}")
        reviewed[key] = review
    for key, row in rows.items():
        observed = current.get(key)
        older = historical.get(key)
        rule = rules.get(key)
        row.update(current=observed, historical=older, shape=rule, field_review=reviewed.get(key), shape_current=check_sizes(rule, observed),
                   shape_historical=check_sizes(rule, older))
        if reviewed.get(key):
            row["assessment"] = reviewed[key]["status"]
        elif row["client_state"] in ("no_static_path", "no_op", "explicit_skip", "event_only"):
            row["assessment"] = row["client_state"]
        elif row["shape_current"]:
            row["assessment"] = "size_only"
        elif row["fixtures"]:
            row["assessment"] = "fixture_only"
        else:
            row["assessment"] = "source_or_envelope_only"
    return sorted(rows.values(), key=lambda x: (x["channel"] != "auth", x["opcode"], x["direction"]))


def href(site, root, out, prefix):
    if not site or not site.get("path"):
        return ""
    path = root / prefix / site["path"]
    if not path.is_file():
        return ""
    try:
        link = quote(Path(os.path.relpath(path, out)).as_posix(), safe="/.")
    except ValueError:
        link = path.as_uri()
    suffix = f':{site["line"]}' if site.get("line") else ""
    return f'<a href="{link}">{escape(path.name + suffix)}</a>'


def summarize(rows, current, historical):
    summary = {"current_runs": len(current["runs"]), "historical_runs": len(historical["runs"]),
               "current_full_login_sequences": sum(bool(r.get("full_login_order_observed")) for r in current["runs"])}
    summary["current_field_review_pending"] = [r["direction"] + " " + r["name"] for r in rows
                                               if r["current"] and not r["field_review"]]
    for channel in ("auth", "world"):
        for direction in ("tx", "rx"):
            part = [r for r in rows if r["channel"] == channel and r["direction"] == direction]
            live = [r for r in part if r["current"]]
            historical_only = [r for r in part if r["historical"] and not r["current"]]
            checked = [r for r in live if r["shape_current"]]
            summary[f"{channel}_{direction}"] = {
                "direction_rows": len(part), "observed_opcodes": len(live),
                "observed_frames": sum(r["current"]["count"] for r in live),
                "opcodes_seen_in_single_login_runs": sum(bool(r["current"].get("current_single_login_frames")) for r in live),
                "historical_only_opcodes": len(historical_only),
                "observed_for_review": [r["name"] for r in live if r["client_state"] in MISSING],
                "size_checked_opcodes": len(checked),
                "size_checked_frames": sum(r["shape_current"]["frames_checked"] for r in checked),
                "size_discrepancies": {r["name"]: r["shape_current"]["different_sizes"] for r in checked
                                       if r["shape_current"]["different_sizes"]},
            }
    return summary


def write_html(rows, summary, out, root, *, evidence=None, manifest=None):
    page = ['''<!doctype html><html lang="ru"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Аудит пакетов WowUnreal</title><style>
body{max-width:1600px;margin:2rem auto;padding:0 1.3rem;font:15px/1.45 "Segoe UI",sans-serif;color:#202733}
h1{font-size:2rem;margin-bottom:.2rem}p{max-width:96ch}form{display:flex;gap:1rem;align-items:center;flex-wrap:wrap;margin:1.2rem 0}input,select{padding:.5rem}
table{border-collapse:collapse;width:100%}th,td{border-bottom:1px solid #d8dfe5;padding:.45rem;text-align:left;vertical-align:top}
th{background:#eaf0f5;position:sticky;top:0}tr[data-gap="1"] td:first-child{border-left:3px solid #bd6024}
a{color:#15568b}code{font-family:Consolas,monospace}small{color:#4d5963}details{min-width:8rem}summary{cursor:pointer}
tr:target{background:#fff0c7;scroll-margin-top:3rem}
</style>''']
    matched = {}
    if evidence is not None:
        paths = evidence["ordinary_client_paths"]
        fields = evidence["ordinary_implemented_fields"]
        matched = {(r["channel"], r["direction"], r["opcode"]): r for r in evidence["rows"]
                   if r["implementation_scope"] == "ordinary_active_or_source_candidate"}
        page.append(f'<h1>Пакеты WowUnreal · {escape(str(manifest["phase"]))}</h1>'
                    f'<p>Установка {escape(manifest["installation_timestamp"])}. '
                    '<a href="sources.json">Источники</a> · <a href="reconciliation.json">Сверка с сервером и оригиналом</a></p>'
                    f'<p>Из <a href="?s=ordinary">{len(matched)} игровых направлений</a> '
                    f'у {paths.get("normal_direct", 0)} есть прямой путь, у {paths.get("generic_range", 0)} общий обработчик. '
                    f'<a href="?s=unimplemented">Без штатного пути осталось {paths.get("no_regular_path", 0)}</a>. '
                    f'<a href="?s=ordinary_partial">Частичная сверка полей у {fields.get("partial", 0)} направлений с обработкой</a>.</p>')
        links = [f'<a href="?q={r["hex"]}&amp;d={r["direction"]}">{r["direction"]} {escape(r["name"])}</a>'
                 for r in matched.values() if r["client_path"] == "no_regular_path" and r["live_frames"]]
        if links:
            page.append('<p>В выбранных сеансах встретились без штатного пути<br>' + ' · '.join(links) + '</p>')
    else:
        page.append('<h1>Пакеты WowUnreal</h1>')
    tx, rx = summary["world_tx"], summary["world_rx"]
    page.append(f'<p>Wrath 3.3.5a, сборка 12340. Сеансов в выборке — {summary["current_runs"]}. '
                f'Клиент отправил {tx["observed_frames"]} и получил {rx["observed_frames"]} игровых сообщений. '
                f'Разных кодов при отправке — {tx["observed_opcodes"]}, при получении — {rx["observed_opcodes"]}. '
                f'Авторизация вынесена в отдельные строки. Сеансов в архиве ранних сборок — {summary["historical_runs"]}.</p>')
    if summary.get("builds_observed"):
        builds = ', '.join(f'{escape(key[:12])} ({count})' for key, count in summary["builds_observed"].items())
        page.append(f'<p>Проверенные сборки и число запусков — {builds}. '
                    f'Полных последовательностей от авторизации до входа в мир — {summary["current_full_login_sequences"]}.</p>')
        if summary["multi_login_runs"]:
            page.append(f'<p>Сообщения участников суммируются в сеансах с несколькими соединениями '
                        f'({escape(", ".join(summary["multi_login_runs"]))}).</p>')
    page.append('''<p><a href="summary.json">Сводка</a> · <a href="matrix.json">Матрица с источниками</a></p>
<p>Строка соответствует коду и направлению. «Выборка» и «Архив» показывают число сообщений. Ноль означает отсутствие наблюдения в выборке.
В архиве учтены входящие сообщения с явной записью сокета. Проверка размера относится к телу игрового пакета. Ссылка на тест указывает на конкретное упражнение в коде. Полнота расшифровки полей требует самостоятельной сверки.</p>
<form><label>Поиск <input id="q" type="search" placeholder="SMSG_TUTORIAL_FLAGS, 0x00FD"></label>
<label>Направление <select id="d"><option value="">Оба</option><option value="tx">Отправка</option><option value="rx">Приём</option></select></label>
<label>Фильтр <select id="s"><option value="">Все строки</option>''')
    if evidence is not None:
        page.append('<option value="ordinary">Игровые направления</option>'
                    '<option value="unimplemented">Игровые без штатного пути</option>'
                    '<option value="ordinary_partial">Игровые с обработкой и частичной сверкой</option>')
    page.append('''<option value="live">Есть в выборке</option><option value="pending">Есть в выборке без сверки полей</option><option value="gap">Встречались, обработка требует проверки</option><option value="field">Поля сверены вручную</option><option value="partial">Поля расходятся или используются частично</option><option value="no_review">Поля ещё не сверены вручную</option><option value="old">Только в архиве</option><option value="missing">Без наблюдения</option><option value="size">Расхождение размера</option></select></label><output id="n"></output></form>
<table><thead><tr><th>Код</th><th>Имя</th><th>Канал / направление</th><th>Путь в клиенте</th><th>Выборка</th><th>Архив</th><th>Размер</th><th>Сверка полей</th><th>Свидетельства</th></tr></thead><tbody>''')
    for row in rows:
        live, old = row["current"], row["historical"]
        size = row["shape_current"]
        need = (live or old) and row["client_state"] in MISSING
        discrepancy = bool(size and size["different_sizes"])
        review = row.get("field_review")
        field_state = review["status"] if review else ""
        ordinary = matched.get((row["channel"], row["direction"], row["opcode"]))
        no_path = ordinary and ordinary["client_path"] == "no_regular_path"
        flags = " ".join(k for k, v in (("live", live), ("old", old and not live), ("missing", not live and not old),
                                         ("ordinary", ordinary), ("unimplemented", no_path),
                                         ("ordinary_partial", ordinary and not no_path and field_state == "partial"),
                                         ("gap", need), ("size", discrepancy), ("field", review and field_state != "envelope_only"),
                                         ("pending", live and not review),
                                         ("no_review", not review or field_state == "envelope_only"),
                                         ("partial", field_state in ("partial", "discrepancy"))) if v)
        links = []
        if ordinary:
            for kind, title in (("ordinary_behavior_oracles", "Действие"), ("native_field_oracles", "Поля в сеансе")):
                for check in ordinary[kind]:
                    link = href({"path": check["receipt"]}, root, out, "")
                    if link:
                        links.append(f'{title} · {escape(check["check"])} · {link}')
        if row.get("definition"):
            links.append("Код в протоколе " + href(row["definition"], root, out, "src/azerothcore-wotlk"))
        if live and live["first"]["path"].endswith(".tsv"):
            links.append("Трасса " + href(live["first"], root, out, ""))
        for heading, sites, prefix in (("Клиент", row["client_sites"], "src/WowUnreal"),
                                       ("Сервер", row["server_sites"], "src/azerothcore-wotlk"),
                                       ("Тест", row["fixtures"], "src/WowUnreal")):
            seen = set()
            for site in sites[:3]:
                link = href(site, root, out, prefix)
                if link and link not in seen:
                    links.append(f'{heading} {link}')
                    seen.add(link)
        if row["shape"]:
            links.append(escape(row["shape"]["layout"]))
        if review:
            fields = review["fields"]
            links.append(escape(fields if isinstance(fields, str) else json.dumps(fields, ensure_ascii=False)))
            for side, name in (("client", "Чтение/запись клиента"), ("server", "Чтение/запись сервера")):
                file, number = review[side].rsplit(":", 1)
                link = href({"path": file, "line": number}, root, out, "")
                if link:
                    links.append(name + " " + link)
        if any(test.get("editor_state") == "Success" for test in row["fixtures"]):
            links.append("Связанный тест прошёл в этом прогоне редактора.")
        details = '<details><summary>Открыть</summary>' + '<br>'.join(links) + '</details>' if links else '—'
        size_text = 'расхождение' if discrepancy else ('совпал' if size else '—')
        page.append(f'<tr id="{row["channel"]}-{row["direction"]}-{row["hex"]}" data-d="{row["direction"]}" data-s="{flags}" data-gap="{int(bool(need))}">'
                    f'<td><code>{row["hex"]}</code></td><td><code>{escape(row["name"])}</code></td>'
                    f'<td>{row["channel"]} / {row["direction"]}</td><td>{escape(STATES.get(row["client_state"], row["client_state"]))}</td>'
                    f'<td>{live["count"] if live else 0}</td><td>{old["count"] if old else 0}</td>'
                    f'<td>{size_text}</td><td>{ {"reviewed_match":"совпали","partial":"частично","discrepancy":"расхождение","envelope_only":"только тип"}.get(field_state,"—") }</td><td>{details}</td></tr>')
    page.append('''</tbody></table><script>
const q=document.querySelector('#q'), d=document.querySelector('#d'), s=document.querySelector('#s'), n=document.querySelector('#n');
const params=new URLSearchParams(location.search);q.value=params.get('q')||'';d.value=params.get('d')||'';s.value=params.get('s')||'';
const rows=[...document.querySelectorAll('tbody tr')].map(row=>({row,text:(row.cells[0].textContent+' '+row.cells[1].textContent+' '+row.cells[3].textContent).toLowerCase()}));
function filter(){let count=0;const term=q.value.trim().toLowerCase();for(const {row,text} of rows){const ok=(!d.value||d.value===row.dataset.d)&&(!s.value||row.dataset.s.split(' ').includes(s.value))&&text.includes(term);row.hidden=!ok;if(ok)count++;}n.value='Строк: '+count;}
document.querySelector('form').addEventListener('input',filter);document.querySelector('form').addEventListener('submit',e=>e.preventDefault());filter();
</script></html>''')
    (out / "packets.html").write_text("\n".join(page), encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("world", "checks", "current", "historical", "shapes", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--editor", action="append", type=Path, default=[])
    parser.add_argument("--field-review", type=Path, action="append", default=[])
    parser.add_argument("--install", type=Path, help="Installed game and package hash receipt")
    parser.add_argument("--json-only", action="store_true", help="Defer HTML until server reconciliation is ready")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[4])
    args = parser.parse_args()
    world, checks, fresh, old, shapes = [load(getattr(args, name)) for name in ("world", "checks", "current", "historical", "shapes")]
    editor = {test["fullTestPath"]: test["state"] for index in args.editor for test in load(index)["tests"]}
    reviews = load_reviews(args.field_review)
    rows = merge(world, checks, index_runs(fresh), index_runs(old), editor, shapes, reviews)
    stats = summarize(rows, fresh, old)
    stats["world_ids"] = world["summary"]["reference_opcode_count"]
    stats["field_reviews"] = dict(Counter(r["status"] for r in reviews))
    stats["current_assessments"] = dict(Counter(r["assessment"] for r in rows if r["current"]))
    stats["world_by_client_state"] = dict(Counter(row["direction"] + ":" + row["client_state"] for row in rows if row["channel"] == "world"))
    stats["auth_direction_rows"] = len(checks["auth"]["packets"])
    stats["shape_contracts"] = len(shapes["contracts"])
    stats["fixture_directions"] = sum(bool(row["fixtures"]) for row in rows)
    stats["fixtures_reexecuted_directions"] = sum(any(t["editor_state"] == "Success" for t in row["fixtures"]) for row in rows)
    stats["installed_game_sha256"] = load(args.install)["installedRuntimeSha256"] if args.install else None
    stats["builds_observed"] = dict(Counter(run["build_sha256"] for run in fresh["runs"] if run.get("build_sha256")))
    stats["multi_login_runs"] = [run["run"] for run in fresh["runs"] if run.get("auth_logon_requests", 0)>1]
    stats["source_revisions"] = {key: world["metadata"].get(key) for key in ("client_revision", "server_revision", "client_source_fingerprint")}
    args.out.mkdir(parents=True, exist_ok=True)
    for name, data in (("summary", stats), ("matrix", rows)):
        (args.out / (name + ".json")).write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    if not args.json_only:
        write_html(rows, stats, args.out.resolve(), args.root.resolve())
    print(f"{stats['world_ids']} world IDs, {stats['auth_direction_rows']} auth directions, {len(rows)} total direction rows")


if __name__ == "__main__":
    main()
