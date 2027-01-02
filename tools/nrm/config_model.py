#!/usr/bin/env python3
"""The configuration of each network function as an object model and as normalized tables.

The classes and attributes come from the management YAML files of 3GPP (TS 28.541, TS 28.538,
TS 28.623); what we can set in addition comes from the JSON schemas of the console. Both are
normalized in the same way:
  one value            -> a column
  a small group        -> columns, named after the group
  a larger group       -> a table with at most one row for its parent
  a list               -> a table with one row for each entry
  a map                -> a table with one row for each key
"""
import copy, functools, glob, json, os, re
import yaml

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SPECS = os.path.join(ROOT, "specs/5G_APIs-REL-19")
SCHEMAS = os.path.join(ROOT, "gui/web/src/schemas/nf-config")
GC, EDGE, GEN = "TS28541_5GcNrm.yaml", "TS28538_EdgeNrm.yaml", "TS28623_GenericNrm.yaml"

# Which class of the standard a network function is.
CLASSES = {
    "aanf": "AanfFunction", "adm": "AdmFunction", "aiotf": "AiotfFunction", "amf": "AmfFunction",
    "ausf": "AusfFunction", "bsf": "BsfFunction", "chf": "ChfFunction", "dccf": "DccfFunction",
    "ddnmf": "DDNMFFunction", "easdf": "EASDFFunction", "ecs": "ECSFunction", "adaes": "ADAESFunction", "seal": "SEALFunction", "ees": "EESFunction",
    "eir": "NgeirFunction", "gmlc": "GmlcFunction", "lmf": "LmfFunction", "mbsmf": "MBSMFFunction", "mfaf": "MfafFunction",
    "n3iwf": "N3iwfFunction", "nef": "NefFunction", "nrf": "NrfFunction", "nsacf": "NsacfFunction",
    "nssaaf": "NssaafFunction", "nssf": "NssfFunction", "nwdaf": "NwdafFunction",
    "pcf": "PcfFunction", "scp": "ScpFunction", "sepp": "SeppFunction", "smf": "SmfFunction",
    "smsf": "SmsfFunction", "tsctsf": "TsctsfFunction", "udm": "UdmFunction", "udr": "UdrFunction",
    "udsf": "UdsfFunction", "upf": "UpfFunction",
}
# Contained in every function and the same everywhere: not repeated.
GENERIC = {"PerfMetricJob", "ThresholdMonitor", "TraceJob", "VsDataContainer", "ManagedNFService",
           "ManagedEdgeNFService"}
# Settings of ours that are an attribute of the standard: they are kept once, there.
SAME = {
    "amf": {"amf_region_id": "amfIdentifier.aMFRegionId", "amf_set_id": "amfIdentifier.aMFSetId",
            "amf_pointer": "amfIdentifier.amfPointer", "supported_slices": "pLMNInfoList.snssai",
            "ngap_bind_address": "EP_N2.localAddress"},
    "ddnmf": {"plmn_id": "plmnId"},
    "n3iwf": {"mcc": "plmnIdList.mcc", "mnc": "plmnIdList.mnc", "n3_address": "EP_N3.localAddress"},
    "sepp": {"mcc": "plmnId.mcc", "mnc": "plmnId.mnc", "fqdn": "fqdn"},
    "smf": {"served_slices": "pLMNInfoList.snssai", "pfcp_bind_address": "EP_N4.localAddress"},
    "smsf": {"plmn_id": "plmnIdList"},
    "upf": {"served_slices": "pLMNInfoList.snssai", "pfcp_bind_address": "EP_N4.localAddress",
            "n3_bind_address": "EP_N3.localAddress",
            "nf_instance_id": "managedNFProfile.nfInstanceID"},
}
INLINE = 4  # so many single values of a group become columns of its parent
RESERVED = {"user", "order", "group", "table", "column", "default", "primary", "check", "end", "all",
            "references", "constraint", "foreign", "unique", "grant", "and", "or", "not", "in", "is", "like", "to", "from", "when", "then", "offset", "limit", "window", "desc", "asc"}


class Table:
    def __init__(self, name, source, parent=None, many=False, label=""):
        self.name, self.source, self.parent, self.many, self.label = name, source, parent, many, label
        self.columns = []   # (name, SQL type, required, source, allowed values)
        self.keys = []      # columns that with the parent identify a row
        self.scalar_list = False
        self.children = []


@functools.lru_cache(None)
def load(file):
    if file.endswith(".json"):
        with open(os.path.join(ROOT, "specs/tmforum", file), encoding="utf-8") as f:
            return json.load(f)["definitions"]
    with open(os.path.join(SPECS, file), encoding="utf-8") as f:
        return yaml.load(f, Loader=getattr(yaml, "CSafeLoader", yaml.SafeLoader))["components"]["schemas"]


def resolve(schema, file, name=""):
    """Follows references and joins allOf; gives the schema, its file and its type name."""
    seen = 0
    while isinstance(schema, dict) and "$ref" in schema:
        target, name = re.split("#/(?:components/schemas|definitions)/", schema["$ref"])
        file = target or file
        schema = load(file)[name]
        seen += 1
        assert seen < 20, name
    return schema or {}, file, name


def properties(schema, file, seen=()):
    """{name: (schema, file, required)} of an object with its allOf, anyOf and oneOf parts."""
    out, required = {}, set(schema.get("required") or [])
    for part in schema.get("allOf", []):
        s, f, n = resolve(part, file)
        if n not in seen:
            out.update(properties(s, f, seen + ((n,) if n else ())))
    for part in schema.get("anyOf", []) + schema.get("oneOf", []):
        s, f, n = resolve(part, file)
        if n in seen:
            continue
        for k, (ps, pf, _) in properties(s, f, seen + ((n,) if n else ())).items():
            out.setdefault(k, (ps, pf, False))  # one of several: may be missing
    for k, s in (schema.get("properties") or {}).items():
        out[k] = (s or {}, file, k in required)
    out = {k: (s, f, r or k in required) for k, (s, f, r) in out.items()}
    if "selectionConditions" in out and not out["selectionConditions"][0].get("$ref"):
        # In the file "type" and "items" stand inside the description (one level too deep).
        out["selectionConditions"] = ({"$ref": "#/components/schemas/SelectionConditions"}, GC, False)
    return out


def snake(name):
    name = re.sub(r"^([a-z])([A-Z]{2,})(?=[A-Z][a-z]|$|[A-Z]*$)", lambda m: m[1].upper() + m[2], name)
    name = re.sub(r"^([a-z])(?=[A-Z]{2,})", lambda m: m[1].upper(), name)
    name = re.sub(r"([a-z0-9])([A-Z])", r"\1_\2", name)
    name = re.sub(r"([A-Z]+)([A-Z][a-z])", r"\1_\2", name)
    name = re.sub(r"[^A-Za-z0-9]+", "_", name).strip("_").lower()
    if name[:1].isdigit():
        name = "n" + name
    return name + "_" if name in RESERVED else name


def kind(schema, file, seen=()):
    """('value', type, enum) | ('list', items) | ('map', values) | ('group', properties) | ('open',)"""
    if schema.get("type") == "array" or "items" in schema:
        return ("list", schema.get("items") or {}, file)
    props = properties(schema, file, seen)
    if props:
        return ("group", props, file)
    extra = schema.get("additionalProperties")
    if isinstance(extra, dict):
        return ("map", extra, file)
    if "enum" in schema:
        values = [v for v in schema["enum"] if v is not None]
        if values and all(isinstance(v, int) and not isinstance(v, bool) for v in values):
            return ("value", "bigint", values)
        return ("value", "text", [str(v) for v in values])
    t = schema.get("type")
    if isinstance(t, list):
        t = next((x for x in t if x != "null"), None)
    if t in ("integer", "number", "boolean", "string"):
        sql = {"integer": "bigint", "number": "numeric", "boolean": "boolean", "string": "text"}[t]
        if schema.get("format") == "date-time":
            sql = "timestamptz"
        return ("value", sql, None)
    parts = schema.get("anyOf", []) + schema.get("oneOf", []) + schema.get("allOf", [])
    found = []
    for p in parts:
        s, f, _ = resolve(p, file)
        if s and set(s) - {"required", "not", "description"}:
            found.append(kind(s, f, seen))
    lists = [k for k in found if k[0] in ("list", "map", "group")]
    if lists:
        return lists[0]
    if found and all(k[0] == "value" for k in found):
        types = {k[1] for k in found}
        enums = [v for k in found for v in (k[2] or [])] if all(k[2] for k in found) else None
        return ("value", types.pop() if len(types) == 1 else "text", enums)
    if not schema or not (set(schema) - {"description", "title", "nullable", "readOnly", "x-parsed-by"}):
        return ("open",)
    return ("open",) if t == "object" else ("value", "text", None)


class Model:
    """The tables of one network function."""

    def __init__(self, nf, shared=()):
        self.nf, self.tables, self.open, self.cut = nf, {}, [], []
        self.shared = set(shared)   # types that have one table, to which others point
        self.types = {}             # type name -> its table, of the shared ones
        self.used = {}              # type name -> [tables that one use of it takes]

    def type_table(self, type_name, schema, file):
        if type_name not in self.types:
            t = self.types[type_name] = self.table(snake(type_name), type_name, None, False, type_name)
            self.fill(t, properties(schema, file, (type_name,)), type_name, "", (type_name,))
        return self.types[type_name].name

    def table(self, wanted, source, parent=None, many=False, label=""):
        base = wanted
        name = base
        if name in self.tables and parent:
            name = f"{parent.name}_{base}"
        n = 2
        while name in self.tables or len(name) > 58:
            name = f"{((parent.name + '_' if parent else '') + base)[-54:].strip('_')}_{n}"
            n += 1
        t = Table(name, source, parent, many, label)
        self.tables[name] = t
        if parent:
            parent.children.append(t)
        return t

    def column(self, table, name, sql, required, source, enum=None, reference=False):
        while name in [c[0] for c in table.columns] + ["id", f"{table.parent.name}_id" if table.parent else "id"]:
            name += "_value"
        table.columns.append((name, sql, required, source, enum, reference))
        return name

    def fill(self, table, props, source, prefix="", seen=()):
        for name, (schema, file, required) in props.items():
            if name in ("@type", "@baseType", "@schemaLocation"):
                continue  # the type system of the REST interface of the TM Forum, no data
            self.add(table, name, schema, file, required, f"{source}.{name}", prefix, seen)

    def add(self, table, name, schema, file, required, source, prefix="", seen=()):
        s, f, type_name = resolve(schema, file)
        col = prefix + snake(name)
        if type_name in self.shared:
            self.column(table, col + "_id", "bigint", required, source, None, self.type_table(type_name, s, f))
            return
        if type_name and type_name in seen:
            self.cut.append(type_name)
            self.column(table, col + "_ref", "text", False, source, None, True)
            return
        inner = seen + ((type_name,) if type_name else ())
        k = kind(s, f, inner)
        if k[0] == "value":
            self.column(table, col, k[1], required, source, k[2], type_name == "Dn")
        elif k[0] == "open":
            self.open.append(source)
            self.column(table, col, "text", required, source, None)
        elif k[0] == "group":
            leaves = [resolve(ps, pf) for ps, pf, _ in k[1].values()]
            small = len(leaves) <= INLINE and all(kind(x[0], x[1], inner)[0] == "value" for x in leaves)
            if small:
                for n, (ps, pf, r) in k[1].items():
                    self.add(table, n, ps, pf, required and r, f"{source}.{n}", col + "_", inner)
            else:
                before = len(self.tables)
                t = self.table(col, source, table, False, type_name)
                self.fill(t, k[1], source, "", inner)
                self.used.setdefault(type_name, []).append(len(self.tables) - before)
        elif k[0] in ("list", "map"):
            self.many(table, col, k, s, source, type_name, inner)

    def many(self, table, col, k, schema, source, type_name, seen):
        item, f, item_type = resolve(k[1], k[2])
        name = re.sub(r"_(list|map|array)$", "", col)
        t = self.table(name, source, table, True, item_type or type_name)
        if k[0] == "map":
            self.column(t, "key", "text", True, source + ".<key>")
            t.keys.append("key")
        if item_type in self.shared:
            target = self.type_table(item_type, item, f)
            col = "member_id" if target == table.name else target + "_id"
            self.column(t, col, "bigint", True, source, None, target)
            if k[0] == "list":
                t.keys.append(col)
            return
        if item_type and item_type in seen:
            self.cut.append(item_type)
            self.column(t, "ref", "text", True, source, None, True)
            return
        inner = seen + ((item_type,) if item_type else ())
        ik = kind(item, f, inner)
        if ik[0] in ("value", "open"):
            if ik[0] == "open":
                self.open.append(source)
            sql, enum = (ik[1], ik[2]) if ik[0] == "value" else ("text", None)
            self.column(t, "value", sql, True, source, enum, item_type == "Dn")
            if k[0] == "list":
                if not schema.get("uniqueItems"):
                    self.column(t, "position", "integer", True, source + ".<position>")
                    t.keys.append("position")
                else:
                    t.keys.append("value")
            t.scalar_list = True
        elif ik[0] == "group":
            if k[0] == "list":
                self.column(t, "position", "integer", True, source + ".<position>")
                t.keys.append("position")
            before = len(self.tables) - 1
            self.fill(t, ik[1], source, "", inner)
            self.used.setdefault(item_type, []).append(len(self.tables) - before)
        else:  # a list of lists
            if k[0] == "list":
                self.column(t, "position", "integer", True, source + ".<position>")
                t.keys.append("position")
            self.many(t, "entry", ik, item, source + "[]", "", inner)


def with_shared_types(build):
    """build(shared types) again until no large or self-containing type is repeated in the model."""
    shared = set()
    while True:
        result = build(shared)
        m = result[0] if isinstance(result, tuple) else result
        more = set(m.cut) | {t for t, n in m.used.items() if t and len(n) > 1 and max(n) >= 3}
        if more <= shared:
            return result
        shared |= more


@functools.lru_cache(None)
def attributes(class_name, file):
    """(attributes, contained classes) of a class of the standard."""
    single, contained = load(file)[class_name + "-Single"], {}
    attrs = {}

    def walk(schema, f):
        s, f, _ = resolve(schema, f)
        for part in s.get("allOf", []):
            walk(part, f)
        for k, v in (s.get("properties") or {}).items():
            if k == "attributes":
                a, af, _ = resolve(v, f)
                attrs.update(properties(a, af))
            elif isinstance(v, dict) and "$ref" in v and re.search(r"-(Multiple|Single)$", v["$ref"]):
                contained[k] = (v["$ref"], f)
    walk(single, file)
    return attrs, contained


# The attributes that every function inherits, and the profile that it registers with at the NRF.
INHERITED = list(properties(load(GEN)["ManagedFunction-Attr"], GEN))
PROFILE = "managedNFProfile"


def standard(nf, common=False, shared=()):
    m = Model(nf, shared)
    class_name = CLASSES.get(nf)
    if not class_name:
        return m, None, {}
    file = EDGE if class_name + "-Single" in load(EDGE) else GC
    attrs, contained = attributes(class_name, file)
    root = m.table(snake(class_name), class_name, None, False, class_name)
    m.column(root, "object_instance", "text", True, "Top.objectInstance")
    root.common = True
    for name, (s, f, r) in attrs.items():
        if not common and (name in INHERITED or name == PROFILE):
            continue
        m.add(root, name, s, f, r, f"{class_name}.{name}")
    ends = {k: v for k, v in contained.items() if k.startswith("EP_")}
    if ends:
        t = m.table("end_point", "EP_RP", root, True, "EP_RP")
        m.column(t, "reference_point", "text", True, "EP_*", list(ends))
        m.column(t, "object_instance", "text", True, "Top.objectInstance")
        t.keys.append("object_instance")
        union = {}
        for k, (ref, f) in ends.items():
            tf = ref.split("#")[0] or f
            cls = re.sub(r"-(Multiple|Single)$", "", ref.split("/")[-1])
            if cls + "-Single" in load(tf):
                for n, p in attributes(cls, tf)[0].items():
                    union.setdefault(n, (p[0], p[1], False))
        for n, (s, f, r) in union.items():
            if common or n not in ("supportedPerfMetricGroups",):
                m.add(t, n, s, f, r, f"EP_*.{n}")
    for k, (ref, f) in contained.items():
        if k in ends or k in GENERIC:
            continue
        tf = ref.split("#")[0] or f
        cls = re.sub(r"-(Multiple|Single)$", "", ref.split("/")[-1])
        if cls + "-Single" not in load(tf):
            continue
        t = m.table(snake(k), cls, root, True, cls)
        m.column(t, "object_instance", "text", True, "Top.objectInstance")
        t.keys.append("object_instance")
        for n, (s, sf, r) in attributes(cls, tf)[0].items():
            if common or n not in INHERITED:
                m.add(t, n, s, sf, r, f"{cls}.{n}")
    return m, class_name, ends


def console_schemas():
    out = {}
    for path in sorted(glob.glob(os.path.join(SCHEMAS, "*.schema.json"))):
        with open(path, encoding="utf-8") as f:
            out[os.path.basename(path)[:-12]] = json.load(f)
    return out


def common_settings(schemas):
    count = {}
    for s in schemas.values():
        for k in s["properties"]:
            count[k] = count.get(k, 0) + 1
    return {k for k, n in count.items() if n >= 20}


def settings(model, nf, schema, skip=()):
    """Adds what we can set, except what the standard has already."""
    root = model.table("setting", f"config/{nf}.json", None, False, "")
    required = set(schema.get("required") or [])
    for name, s in schema["properties"].items():
        if name not in skip:
            model.add(root, name, s, "", name in required, name)
    return root


def sql(model, schema_name):
    q = lambda s: "'" + str(s).replace("'", "''") + "'"
    out = [f"CREATE SCHEMA {schema_name};", f"SET search_path TO {schema_name};"]
    for t in model.tables.values():
        lines = []
        if t.parent:
            ref = f"{t.parent.name}_id"
            lines.append(f"    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY")
            lines.append(f"    {ref} bigint NOT NULL REFERENCES {t.parent.name}(id) ON DELETE CASCADE")
        else:
            lines.append("    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY")
        for name, typ, required, _, enum, _ in t.columns:
            c = f"    {name} {typ}" + (" NOT NULL" if required else "")
            if enum:
                c += f" CHECK ({name} IN ({', '.join(q(v) if typ == 'text' else str(v) for v in enum)}))"
            lines.append(c)
        if t.parent:
            keys = [f"{t.parent.name}_id"] + (t.keys if t.many else [])
            lines.append(f"    UNIQUE ({', '.join(keys)})")
        out.append(f"CREATE TABLE {t.name} (\n" + ",\n".join(lines) + "\n);")
        out.append(f"COMMENT ON TABLE {t.name} IS {q(t.source)};")
        for name, _, _, source, _, _ in t.columns:
            out.append(f"COMMENT ON COLUMN {t.name}.{name} IS {q(source)};")
    for t in model.tables.values():
        for name, _, _, _, _, ref in t.columns:
            if isinstance(ref, str):
                out.append(f"ALTER TABLE {t.name} ADD FOREIGN KEY ({name}) REFERENCES {ref}(id);")
    return "\n".join(out) + "\n"


# --- management of the whole network (OSS): every other class of the management files ----------------------
OSS = [
    ("oss_generic", "Network, elements and their management", ["TS28623_GenericNrm.yaml", "TS28623_FeatureNrm.yaml"]),
    ("oss_5gc", "Shared objects of the 5G core", [GC]),
    ("oss_slice", "Network slices", ["TS28541_SliceNrm.yaml"]),
    ("oss_edge", "Edge computing", [EDGE]),
    ("oss_measurement", "Measurements, thresholds and traces",
     ["TS28623_PmControlNrm.yaml", "TS28623_ThresholdMonitorNrm.yaml", "TS28623_TraceControlNrm.yaml",
      "TS28623_QoEMeasurementCollectionNrm.yaml", "TS28623_ManagementDataCollectionNrm.yaml"]),
    ("oss_alarm", "Alarms, notifications, files and service registry",
     ["TS28111_FaultNrm.yaml", "TS28623_SubscriptionControlNrm.yaml", "TS28623_FileManagementNrm.yaml",
      "TS28623_MnSRegistryNrm.yaml", "TS28623_ExternalDataMgmtNrm.yaml", "TS28318_DsoNrm.yaml"]),
    ("oss_access", "Access of managers to the management", ["TS28319_MsacNrm.yaml"]),
    ("oss_automation", "Intents, closed loops and assurance",
     ["TS28312_IntentNrm.yaml", "TS28567_CclNrm.yaml", "TS28536_CoslaNrm.yaml"]),
    ("oss_analytics", "Analytics, AI models, digital twin and energy",
     ["TS28104_MdaNrm.yaml", "TS28105_AiMlNrm.yaml", "TS28561_NdtNrm.yaml", "TS28310_EnergyInformationNrm.yaml"]),
]


def function(nf, schema, common):
    """(model, class, end points) of a network function with what we can set in addition."""
    def build(shared):
        m, cls, ends = standard(nf, False, shared)
        settings(m, nf, schema, common | set(SAME.get(nf, {})))
        return m, cls, ends
    return with_shared_types(build)


def management(name, files, shared=()):
    """All classes of these files that are no network function of ours."""
    m, classes = Model(name, shared), []
    for file in files:
        schemas = load(file)
        for key in schemas:
            cls = key[:-7] if key.endswith("-Single") else ""
            if not cls or cls.startswith("EP_") or cls in CLASSES.values() or \
                    cls == "VsDataContainer":
                continue
            attrs = attributes(cls, file)[0]
            t = m.table(snake(cls), cls, None, False, cls)
            m.column(t, "object_instance", "text", True, "Top.objectInstance")
            classes.append((cls, file))
            for n, (s, f, r) in attrs.items():
                if (n not in INHERITED or n == "userLabel") and n != PROFILE:
                    m.add(t, n, s, f, r, f"{cls}.{n}")
    return m, classes


def shared_profile(shared=()):
    """What every function of the standard has: the inherited attributes and its profile at the NRF."""
    m = Model("common", shared)
    root = m.table("managed_function", "ManagedFunction", None, False, "ManagedFunction")
    m.column(root, "object_instance", "text", True, "Top.objectInstance")
    for n, (s, f, r) in properties(load(GEN)["ManagedFunction-Attr"], GEN).items():
        m.add(root, n, s, f, r, f"ManagedFunction.{n}")
    m.add(root, PROFILE, {"$ref": "#/components/schemas/ManagedNFProfile"}, GC, False, PROFILE)
    return m


def shared_settings(schemas):
    m, common = Model("common_settings"), common_settings(schemas)
    best = {"properties": {}}
    for s in schemas.values():
        for k, v in s["properties"].items():
            if k in common:
                best["properties"].setdefault(k, v)
    settings(m, "common", best)
    return m


# --- business (BSS): entities of the TM Forum files that our own database does not have yet ---------------
TMFORUM = [
    ("tmf_customer", "Customer and accounts", "Customer", [("629", "Customer"), ("666", "BillingAccount"),
     ("666", "FinancialAccount"), ("666", "SettlementAccount"), ("666", "BillingCycleSpecification"),
     ("666", "BillFormat"), ("666", "BillPresentationMedia")]),
    ("tmf_product_order", "Product order", "Customer", [("622", "ProductOrder"), ("622", "CancelProductOrder")]),
    ("tmf_product_inventory", "Products that customers have", "Product", [("637", "Product")]),
    ("tmf_service_catalog", "Service catalogue", "Service", [("633", "ServiceSpecification"),
     ("633", "ServiceCandidate"), ("633", "ServiceCategory"), ("633", "ServiceCatalog")]),
    ("tmf_service", "Services and their orders", "Service", [("638", "Service"), ("641", "ServiceOrder")]),
    ("tmf_resource", "Resources and their orders", "Resource", [("639", "Resource"), ("652", "ResourceOrder")]),
    ("tmf_usage", "Usage", "Product", [("635", "Usage"), ("635", "UsageSpecification")]),
    ("tmf_billing", "Bills", "Customer", [("678", "CustomerBill"), ("678", "AppliedCustomerBillingRate"),
     ("678", "CustomerBillOnDemand")]),
    ("tmf_payment", "Payments", "Customer", [("676", "Payment"), ("676", "Refund")]),
    ("tmf_event", "Events", "Common", [("688", "Topic"), ("688", "Event")]),
]


def tmforum(name, entities, shared=()):
    m = Model(name, shared)
    for number, entity in entities:
        file = os.path.basename(glob.glob(os.path.join(ROOT, f"specs/tmforum/TMF{number}*.json"))[0])
        t = m.table(snake(entity), f"TMF{number} {entity}", None, False, entity)
        for n, (s, f, r) in properties(load(file)[entity], file).items():
            if not n.startswith("@"):  # the type system of the REST interface, no data
                m.add(t, "key" if n == "id" else n, s, f, r, f"TMF{number} {entity}.{n}")
    return m
