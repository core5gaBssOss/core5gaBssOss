{{/*
The NF's config: the generated files/mbsf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "mbsf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/mbsf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
