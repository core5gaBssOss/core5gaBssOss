{{/*
The NF's config: the generated files/mf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "mf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/mf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
