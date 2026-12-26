{{/*
The NF's config: the generated files/cbcf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "cbcf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/cbcf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
