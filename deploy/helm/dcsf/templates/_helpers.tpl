{{/*
The NF's config: the generated files/dcsf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "dcsf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/dcsf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
