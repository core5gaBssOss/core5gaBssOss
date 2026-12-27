{{/*
The NF's config: the generated files/nsms.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "nsms.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/nsms.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
