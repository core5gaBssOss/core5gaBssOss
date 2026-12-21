{{/*
The NF's config: the generated files/hss.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "hss.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/hss.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
