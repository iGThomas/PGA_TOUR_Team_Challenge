#!/usr/bin/env python3
"""
Build-PgaSqliteDb.py - build the PGA TOUR Team Challenge cabinet database as SQLite.

Translates the decrypted cabinet schema into SQLite,
seeds it and provisions a free-play cabinet, so the game runs with no SQL Server.

Inputs (the decrypted schema files of the disc):
    pgacabinet.txt          schema DDL + stored procs + GlobalVariable seeds
    pgacabinet_Content.txt  seed rows
    <GvrPlus>\\schema\\game  operator pricing and PGA .tbl files

Usage:
    python Build-PgaSqliteDb.py <pgacabinet.txt> <out.db> <content.txt> <tbl_dir>
"""
import sys, re, os, sqlite3

# PGA's entry in GvrGame (from pgacabinet_Content.txt).
PGA_GAME_CODE = 'PGA02006'
PGA_GAME_ID = 3833


# ---------------------------------------------------------------- schema

def normalize_type(sqltype):
    """Strip SQL Server's optional brackets around the type name.

    The schema mixes both styles: most tables declare `[Col] bigint`,
    but GlobalVariable declares `[GlobalVariableId] [bigint] NOT NULL`. Without
    stripping, the type reads as '[bigint]', no mapping matches, and the column
    silently becomes TEXT - which handed PLUSDE a String where it expects an
    Int64 and crashed the shell with an access violation inside its mixed-mode
    code the moment it read GlobalVariable. Only that one table is affected,
    and it is the first thing the shell queries.
    """
    return re.sub(r'[\[\]]', '', sqltype).strip()


def sqlite_type(sqltype):
    """SQL Server -> SQLite type affinity."""
    t = normalize_type(sqltype).lower()
    base = re.split(r'[\s(]', t, 1)[0]
    if base in ('bigint', 'int', 'integer', 'smallint', 'tinyint', 'bit'):
        return 'INTEGER'
    if base in ('float', 'real', 'decimal', 'numeric', 'money', 'smallmoney'):
        return 'REAL'
    if base in ('binary', 'varbinary', 'image', 'timestamp', 'rowversion'):
        return 'BLOB'
    return 'TEXT'


def parse_tables(sql_text):
    """Yield (table_name, [(col, type, is_pk)]) for each CREATE TABLE block."""
    lines = sql_text.splitlines()
    i, n = 0, len(lines)
    ct_re = re.compile(r'^\s*CREATE\s+TABLE\s+\[?(?:dbo\]?\.\[?)?([A-Za-z0-9_]+)\]?', re.I)
    while i < n:
        m = ct_re.match(lines[i])
        if not m:
            i += 1
            continue
        table = m.group(1)
        cols = []
        i += 1
        while i < n and lines[i].strip() in ('', '('):
            i += 1
        while i < n:
            raw = lines[i].strip()
            if raw.startswith(')'):
                i += 1
                break
            if raw.startswith('('):
                raw = raw[1:].strip()
            cm = re.match(r'\[?([A-Za-z0-9_]+)\]?\s+(.+?)\s*,?\s*$', raw)
            if cm:
                rest = cm.group(2)
                cols.append((cm.group(1), rest, bool(re.search(r'PRIMARY\s+KEY', rest, re.I))))
            i += 1
        if cols:
            yield table, cols


def parse_tsql_args(s):
    """Split a T-SQL EXEC argument list into python values."""
    vals, cur, inq, i = [], '', False, 0
    while i < len(s):
        ch = s[i]
        if inq:
            if ch == "'":
                if i + 1 < len(s) and s[i + 1] == "'":
                    cur += "'"
                    i += 2
                    continue
                inq = False
            else:
                cur += ch
        elif ch == "'":
            inq = True
        elif ch == ',':
            vals.append(cur.strip())
            cur = ''
        else:
            cur += ch
        i += 1
    if cur.strip() != '' or vals:
        vals.append(cur.strip())

    out = []
    for tok in vals:
        t = tok.strip()
        if t.upper() == 'NULL' or t == '':
            out.append(None)
            continue
        if re.match(r'^-?\d+$', t):
            out.append(int(t))
            continue
        if re.match(r'^-?\d*\.\d+([eE]-?\d+)?$', t):
            out.append(float(t))
            continue
        out.append(t)
    return out


# ---------------------------------------------------------------- seeding

def seed_content(cur, tbl_cols, content_path):
    """Apply 'Exec SP_(Insert|InsertOrUpdate)_<Table> args' lines as upserts.

    Every SP_InsertOrUpdate_<T> declares its parameters in
    the same order as the table's DDL columns, so positional mapping is correct.
    """
    rx = re.compile(r'^\s*Exec\s+SP_(?:InsertOrUpdate|Insert)_([A-Za-z0-9_]+)\s+(.*\S)\s*$', re.I)
    applied, skipped, per_table = 0, 0, {}
    for line in open(content_path, encoding='utf-8', errors='replace'):
        m = rx.match(line)
        if not m:
            continue
        table = m.group(1)
        cols = tbl_cols.get(table.lower())
        if not cols:
            skipped += 1
            continue
        vals = parse_tsql_args(m.group(2))
        # proc bodies pass @params, not data
        if vals and isinstance(vals[0], str) and vals[0].startswith('@'):
            continue
        use = cols[:len(vals)]
        vals = vals[:len(use)]
        try:
            cur.execute('INSERT OR REPLACE INTO "%s" (%s) VALUES (%s)'
                        % (table, ','.join('"%s"' % c for c in use), ','.join('?' * len(use))), vals)
            applied += 1
            per_table[table] = per_table.get(table, 0) + 1
        except sqlite3.Error as e:
            skipped += 1
            if skipped <= 5:
                print('  seed !! %s: %s' % (table, e))
    return applied, skipped, per_table


def seed_global_variables(cur, schema_path):
    """GlobalVariable's seed rows live in the SCHEMA file, not the content file.

    seed_content() never sees them, so the table would ship
    empty and the shell's post-race logic would have no row to read or update.
    GlobalVariable also has no PRIMARY KEY in the OEM DDL (the upsert lives in
    SP_InsertOrUpdate_GlobalVariable), so the unique index is added that restores
    the stored proc's semantics -- otherwise INSERT OR REPLACE appends
    duplicates and the shell reads a stale first row.
    """
    rx = re.compile(r'^\s*Exec\s+SP_(?:InsertOrUpdate|Insert)_GlobalVariable\s+(.*\S)\s*$', re.I)
    rows = []
    for line in open(schema_path, encoding='utf-8', errors='replace'):
        m = rx.match(line)
        if not m:
            continue
        vals = parse_tsql_args(m.group(1))
        if len(vals) >= 4 and isinstance(vals[0], int):
            # keep native types: the id and ModifiedDate are bigint columns and the
            # game reads them as Int64, so do not stringify them here
            rows.append([v if v is not None else '' for v in vals[:4]])
    if not rows:
        print('  !! no GlobalVariable seed rows found')
        return 0
    cur.execute('CREATE UNIQUE INDEX IF NOT EXISTS ux_GlobalVariable_Id '
                'ON GlobalVariable(GlobalVariableId)')
    for r in rows:
        cur.execute('INSERT OR REPLACE INTO "GlobalVariable" '
                    '(GlobalVariableId,VariableName,VariableValue,ModifiedDate) VALUES (?,?,?,?)', r)
    print('  seed: GlobalVariable = %d rows + unique id index' % len(rows))
    return len(rows)


# ---------------------------------------------------------------- provisioning

_PLUS_TBL = [
    ('ProductDefinition', 'a+productdefinition.tbl'),
    ('PricingModel', 'a+pricingmodel.tbl'),
    ('ProductPricing', 'a+productpricing.tbl'),
    ('UpchargePricing', 'a+upchargepricing.tbl'),
    ('CollectionCategory', 'a+collectioncategory.tbl'),
    ('LedgerCategory', 'a+ledgercategory.tbl'),
    ('PricingConfiguration', 'a+pricingconfiguration.tbl'),
    ('RegionalPricingAvailability', 'a+regionalpricingavailability.tbl'),
    ('OperatorSplit', 'a+operatorsplit.tbl'),
]


# PGA bulk loads, mirroring PgaWeather.sql. Its fourth load (CourseSelect_PGA4) targets a
# table that no schema or plug-in references, so it is left out.
_PGA_TBL = [
    ('WeatherForecast_PGA4', 'pgaweatherforecast.tbl'),
    ('PlayingConditions_PGA4', 'pgaplayingconditions.tbl'),
    ('StringTable_PGA4', 'pgastrings.tbl'),
]


def _parse_tbl(path):
    """Pipe-delimited operator .tbl file (the BULK INSERT source of adminplus.sql)."""
    raw = open(path, 'rb').read().decode('latin-1')
    # The BULK INSERT row terminator is '|\\r', so a text field may hold a bare line feed.
    rows = []
    for row in re.split(r'\|\r\n?', raw):
        row = row.strip('\r\n')
        if row:
            rows.append(row.split('|'))
    return rows


def provision_plus(cur, tbl_cols, tbl_dir, free_play=True):
    """Make the DB usable by a standalone (non-networked, coin-less) cabinet."""

    suffix = '_PGA4'
    game_code, game_id = PGA_GAME_CODE, PGA_GAME_ID
    print('  provision: schema %s, game %s (id %s)' % (suffix, game_code, game_id))

    # 1) operator pricing tables. Without these the Plus pricing lookup finds
    #    nothing and the frontend spins in its pricing-init retry loop.
    if tbl_dir and os.path.isdir(tbl_dir):
        disk = {f.lower(): f for f in os.listdir(tbl_dir)}
        for table, fname in _PLUS_TBL + _PGA_TBL:
            real = disk.get(fname.lower())
            cols = tbl_cols.get(table.lower())
            if not real or not cols:
                continue
            rows = _parse_tbl(os.path.join(tbl_dir, real))
            cur.execute('DELETE FROM "%s"' % table)
            n = 0
            for r in rows:
                if len(r) == len(cols) + 1 and r[-1] == '':
                    r = r[:-1]
                if len(r) != len(cols):
                    continue
                cur.execute('INSERT INTO "%s" (%s) VALUES (%s)'
                            % (table, ','.join('"%s"' % c for c in cols), ','.join('?' * len(cols))),
                            [None if v == '' else v for v in r])
                n += 1
            print('  provision %-28s %d rows' % (table, n))
    else:
        print('  provision: pricing .tbl dir not found - PricingModel left EMPTY (frontend will hang)')

    # 1b) a pricing model in the cabinet's OWN region. The .tbl seed ships one
    #     "World Offline" model (RegionId 3992, code XX), but InitializeCabinetBilling
    #     wipes CabinetBilling every boot and rebuilds it from
    #     `PricingModel WHERE GameId=? AND RegionId=<cabinet region> AND DefaultForRegion=1`.
    #     A standalone cabinet with no operator/location defaults to region US (1234),
    #     so the World model is never matched and the rebuild yields no billing ->
    #     "Cabinet Billing Not Found" -> the shell loops in PLAYSTATE_RUN_GAME. Clone the
    #     seeded default model (and its ProductPricing) into the cabinet's region.
    def _clone_pricing_into_region(region_id):
        src = cur.execute("SELECT PricingModelId FROM PricingModel "
                          "WHERE GameId=? AND DefaultForRegion='1' "
                          "ORDER BY PricingModelId LIMIT 1", (game_id,)).fetchone()
        if not src:
            print('  provision: no seeded PricingModel to clone (pricing .tbl missing?)')
            return
        exists = cur.execute("SELECT 1 FROM PricingModel WHERE GameId=? AND RegionId=? "
                             "AND DefaultForRegion='1' LIMIT 1", (game_id, region_id)).fetchone()
        if exists:
            return
        src_pm = src[0]

        def _clone_row(table, pk, overrides):
            cols = [r[1] for r in cur.execute('PRAGMA table_info([%s])' % table)]
            new_id = (cur.execute('SELECT MAX(%s) FROM [%s]' % (pk, table)).fetchone()[0] or 0) + 1
            for row in cur.execute('SELECT %s FROM [%s] WHERE PricingModelId=?'
                                   % (','.join('[%s]' % c for c in cols), table), (src_pm,)).fetchall():
                data = dict(zip(cols, row))
                data[pk] = new_id
                data.update(overrides)
                cur.execute('INSERT INTO [%s] (%s) VALUES (%s)'
                            % (table, ','.join('[%s]' % c for c in data), ','.join('?' * len(data))),
                            list(data.values()))
                new_id += 1
                yield data

        new_pm = None
        for d in _clone_row('PricingModel', 'PricingModelId',
                            dict(RegionId=region_id, DefaultForRegion='1')):
            new_pm = d['PricingModelId']
        if new_pm is not None and 'productpricing' in tbl_cols:
            n = len(list(_clone_row('ProductPricing', 'ProductPricingId',
                                    dict(RegionId=region_id, PricingModelId=new_pm))))
            print('  provision: cloned PricingModel %s -> %s (region %s) + %d ProductPricing'
                  % (src_pm, new_pm, region_id, n))

    try:
        us = cur.execute("SELECT RegionLookupId FROM RegionLookup WHERE RegionCode='US'").fetchone()
        if us:
            _clone_pricing_into_region(us[0])
    except sqlite3.Error as e:
        print('  provision !! region clone: %s' % e)

    # 2) a registered free-play cabinet so GvrCabinet[0]/CabinetBilling[0] resolve.
    #    The frontend reads PricingModelId + RegionId from CabinetBilling[0], then
    #    looks the model up as `PricingModel WHERE PricingModelId=? ` and
    #    `... WHERE GameId=? AND RegionId=? AND DefaultForRegion=1`. Point the
    #    cabinet at the real seeded default model for this game (2.0.2: id 15003,
    #    region 3992) so both lookups resolve; the OEM 1234/12000 are only a last
    #    resort when no model was seeded.
    pm, region = 12000, 1234
    try:
        row = cur.execute("SELECT PricingModelId, RegionId FROM PricingModel "
                          "WHERE GameId=? AND DefaultForRegion='1' "
                          "ORDER BY PricingModelId LIMIT 1", (game_id,)).fetchone()
        if row:
            pm, region = row[0], row[1]
    except sqlite3.Error:
        pass

    def synth(table, colvals):
        cols = tbl_cols.get(table.lower())
        if not cols:
            print('  provision: %s not in schema, skipped' % table)
            return
        data = {k: v for k, v in colvals.items() if k in cols}
        cur.execute('DELETE FROM "%s" WHERE "%s"=?' % (table, cols[0]), (colvals[cols[0]],))
        cur.execute('INSERT INTO "%s" (%s) VALUES (%s)'
                    % (table, ','.join('"%s"' % c for c in data), ','.join('?' * len(data))),
                    list(data.values()))

    synth('GvrCabinet', dict(
        GvrCabinetId=0, CreationDate='2008-08-26 12:00:00', ModifiedDate=0, PropagationDate=0,
        CabinetId=0, OperatorNumber=0, DongleNumber=0, SerialNumber='HOME00000001',
        GameTitle='PGA4', GameVersion='4.0.0', CabinetNumber=0, Status='A',
        GvrCabinetLocationId=0, CabinetPWD='', GvrOperatorId=0, GvrIspAccountId=0, WebCanSearch=0))
    synth('CabinetBilling', dict(
        CabinetBillingId=0, CreationDate='2008-08-26 12:00:00', ModifiedDate=0, PropagationDate=0,
        CabinetId=0, DongleId=0, OperatorId=0, PricingModelId=pm, RegionId=region))
    print('  provision: GvrCabinet[0] + CabinetBilling[0] (PricingModel %s, Region %s)' % (pm, region))

    # 3) free play. The OEM row ships FreePlay=0 because this is coin-op software:
    #    with no coin mechanism the frontend would ask for credits it can never
    #    receive. This is the one value deliberately changed from the OEM
    #    cabinet settings; it stays a normal operator setting (O key -> operator
    #    menu) so genuine coin-op behaviour can be restored.
    if free_play:
        try:
            n = cur.execute('UPDATE CabinetConfiguration%s SET FreePlay=1' % suffix).rowcount
            print('  provision: CabinetConfiguration%s.FreePlay = 1 (%d row(s))' % (suffix, n))
        except sqlite3.Error as e:
            print('  provision !! FreePlay: %s' % e)

    # 3b) the plug-in's factory values for the settings a first start would have written
    #     (Operator_ResetFactoryDefaults). The seed row holds 0, which would mean silence.
    try:
        n = cur.execute('UPDATE CabinetConfiguration_PGA4 SET SoundVolume=3, AnnouncerVolume=2, '
                        'AttractMode=2, DisableTimeZoneSetting=1').rowcount
        print('  provision: CabinetConfiguration_PGA4 factory sound + no time-zone change (%d row(s))' % n)
    except sqlite3.Error as e:
        print('  provision !! factory values: %s' % e)

    # 3c) mark the operator's first-time setup as done. On the first start PGAPlugIn's
    #     Operator_FirstTime_Init runs when GlobalVariable gOperatorFirstTimeInitilized (sic)
    #     is 0: Operator_ResetFactoryDefaults overwrites the row above (free play off) and
    #     TimeZone_SetByIndex changes the PC's time zone.
    try:
        n = cur.execute("UPDATE GlobalVariable SET VariableValue='1' "
                        "WHERE VariableName='gOperatorFirstTimeInitilized'").rowcount
        print('  provision: GlobalVariable gOperatorFirstTimeInitilized = 1 (%d row(s))' % n)
    except sqlite3.Error as e:
        print('  provision !! gOperatorFirstTimeInitilized: %s' % e)

    # 3d) no "Instant Online" registration wizard: a home PC has no GlobalVR server to call.
    #     The shell opens the wizard while this value is 0, so it is set in both cases.
    try:
        n = cur.execute("UPDATE GlobalVariable SET VariableValue='1' WHERE VariableName='InstantOnlineOff'").rowcount
        if not n:
            nid = (cur.execute('SELECT MAX(GlobalVariableId) FROM GlobalVariable').fetchone()[0] or 0) + 1
            cur.execute('INSERT INTO GlobalVariable (GlobalVariableId,VariableName,VariableValue,ModifiedDate) VALUES (?,?,?,0)',
                        (nid, 'InstantOnlineOff', '1'))
        print('  provision: GlobalVariable InstantOnlineOff = 1')
    except sqlite3.Error as e:
        print('  provision !! InstantOnlineOff: %s' % e)

    # 3e) the shell compares the dongle's region with the first GvrIspCountry row.
    try:
        cols = tbl_cols.get('gvrispcountry', [])
        if not cur.execute('SELECT 1 FROM GvrIspCountry LIMIT 1').fetchone():
            row = dict(GvrIspCountryId=1, CreationDate='2006-10-13 17:05:37', ModifiedDate=0, PropagationDate=0,
                       CountryCode='US', IspName='', CountryName='United States')
            row = {k: v for k, v in row.items() if k in cols}
            cur.execute('INSERT INTO GvrIspCountry (%s) VALUES (%s)' % (','.join('"%s"' % k for k in row), ','.join('?' * len(row))),
                        list(row.values()))
        print('  provision: GvrIspCountry = US')
    except sqlite3.Error as e:
        print('  provision !! GvrIspCountry: %s' % e)

    # 4) point the cabinet's game identity at PGA's GvrGame row.
    try:
        row = cur.execute('SELECT GvrGameId, GameName FROM GvrGame WHERE GameCode=?',
                          (game_code,)).fetchone()
        if row:
            print('  provision: GvrGame %s = id %s (%s)' % (game_code, row[0], row[1]))
        else:
            cur.execute('INSERT OR REPLACE INTO GvrGame '
                        '(GvrGameId,CreationDate,ModifiedDate,PropagationDate,GameCode,GameName,OnlineSupport) '
                        'VALUES (?,?,?,?,?,?,?)',
                        (game_id, '2008-08-26 12:00:00', 0, 0, game_code, game_code, 0))
            print('  provision: GvrGame %s inserted (id %s)' % (game_code, game_id))
    except sqlite3.Error as e:
        print('  provision !! GvrGame: %s' % e)


# ---------------------------------------------------------------- main

def main():
    src = sys.argv[1] if len(sys.argv) > 1 else 'pgacabinet.txt'
    out = sys.argv[2] if len(sys.argv) > 2 else 'game.db'
    here = os.path.dirname(os.path.abspath(src))

    content = sys.argv[3] if len(sys.argv) > 3 else os.path.join(here, 'pgacabinet_Content.txt')
    tbl_dir = sys.argv[4] if len(sys.argv) > 4 else None
    if not tbl_dir:
        for cand in (os.path.join(here, 'game'), os.path.join(here, 'scripts'), here):
            if os.path.exists(os.path.join(cand, 'a+pricingmodel.tbl')):
                tbl_dir = cand
                break

    text = open(src, encoding='utf-8', errors='replace').read()
    if os.path.exists(out):
        os.remove(out)
    con = sqlite3.connect(out)
    cur = con.cursor()

    tables = list(parse_tables(text))
    for table, cols in tables:
        pk_cols = [c for c in cols if c[2]]
        coldefs = []
        for (name, sqltype, is_pk) in cols:
            d = '"%s" %s' % (name, sqlite_type(sqltype))
            if is_pk and len(pk_cols) == 1:
                d += ' PRIMARY KEY'
            coldefs.append(d)
        cur.execute('DROP TABLE IF EXISTS "%s"' % table)
        cur.execute('CREATE TABLE "%s" (\n  %s\n)' % (table, ',\n  '.join(coldefs)))

    # original SQL Server column types, so the provider can type DataColumns
    # correctly (bigint->Int64, datetime->DateTime, bit->bool, ...)
    cur.execute('DROP TABLE IF EXISTS "_gvrmeta"')
    cur.execute('CREATE TABLE "_gvrmeta" (tbl TEXT, col TEXT, sstype TEXT)')
    for table, cols in tables:
        for (name, sqltype, _pk) in cols:
            # normalized, so the provider's own type map sees 'bigint', not '[bigint]'
            cur.execute('INSERT INTO "_gvrmeta" (tbl,col,sstype) VALUES (?,?,?)',
                        (table, name, normalize_type(sqltype)))
    con.commit()
    print('schema: %d tables created in %s' % (len(tables), out))

    tbl_cols = {t.lower(): [c[0] for c in cols] for t, cols in tables}

    if content and os.path.exists(content):
        applied, skipped, per_table = seed_content(cur, tbl_cols, content)
        con.commit()
        print('seed: %d rows applied, %d skipped (%s)' % (applied, skipped, os.path.basename(content)))
        for t in sorted(per_table, key=lambda k: -per_table[k])[:6]:
            print('   %-28s %d' % (t, per_table[t]))
    else:
        print('seed: content file not found (%s)' % content)

    seed_global_variables(cur, src)
    con.commit()

    provision_plus(cur, tbl_cols, tbl_dir)
    con.commit()

    cur.execute("SELECT count(*) FROM sqlite_master WHERE type='table'")
    print('done: %d tables, %s' % (cur.fetchone()[0], out))
    con.close()


if __name__ == '__main__':
    main()
