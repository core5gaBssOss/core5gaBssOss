{{/*
The NF's config: the generated files/mmsc.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "mmsc.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/mmsc.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
