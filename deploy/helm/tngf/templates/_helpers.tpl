{{/*
The NF's config: the generated files/tngf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "tngf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/tngf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
